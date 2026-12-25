// Per-eye clip-space correction in the game's vertex shaders (after the RDR1
// EyePositionPatch, adapted to gta4_native's SPIR-V).
//
// M4c: the correction is affine, gl_Position = m * gl_Position + o (o: vec4
// push member at offset 128). A view-space eye shift is a constant clip-space
// offset (-ipd * row 0 of the projection), whatever the shader does to z.
// The earlier m = P^-1 T P recovered view depth from clip z, so light volumes
// and sky shaders that rewrite z were thrown off screen in the right eye.
//
// gta4_native vertex shaders already have a push-constant block (bank
// addresses, temporal data; at most 48 bytes) and read the guest constant
// bank through a uniform buffer (binding 0 after RewriteSpirvConstantBankToUbo).
// Shaders that read a projection register (c0..c11: gWorld, gWorldView,
// gWorldViewProj) get a `mat4` member appended to their push
// block at offset 64 (ColMajor, MatrixStride 16; the pipeline layout's range
// is widened to 128 bytes) and, before every OpReturn of the entry point,
//   gl_Position = m * gl_Position.
// Native (left-eye) draws push the identity there; the right-eye replay pushes
// the clip correction C. Screen-space shaders (no camera register) are left
// unchanged, so a replay can push C for every draw.
// (M4c onwards both eyes push m = identity and the right eye's o; K1-S can drop the m *
// multiply from the tail: PatchVertexEyeMatrix affine_tail, quest/stereo/k1_spirv.h.)
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace quest_stereo {

enum class SpirvPatchStatus {
  kPatched, kNotVertex, kNoCamera, kNoPosition, kUnsupported, kInvalid
};

inline const char* SpirvPatchStatusName(SpirvPatchStatus s) {
  switch (s) {
    case SpirvPatchStatus::kPatched: return "patched";
    case SpirvPatchStatus::kNotVertex: return "not-vertex";
    case SpirvPatchStatus::kNoCamera: return "no-camera";
    case SpirvPatchStatus::kNoPosition: return "no-position";
    case SpirvPatchStatus::kUnsupported: return "unsupported";
    case SpirvPatchStatus::kInvalid: return "invalid";
  }
  return "?";
}

// Shaders that project world geometry read gWorld / gWorldView /
// gWorldViewProj (c0..c11). Full-screen passes read only gViewInverse
// (c12..c15) to build view rays and output screen-space positions: shifting
// those moved the whole lit image ~20 px against its texture coordinates (a
// ghost copy in the right eye), so c12..c15 alone does not count.
constexpr int64_t kProjectionRegisters = 12;
constexpr uint32_t kEyeMatrixOffset = 64;      // bytes, in the push-constant block
constexpr uint32_t kEyeClipOffsetOffset = 128;  // vec4 o

// gta4_quest_k1_eye_affine, latched at the first VS registration: affine_tail = true writes the
// tail
//   %s = OpFAdd %v4float %p %o            (%s decorated NoContraction)
// instead of %s = (m * %p) + %o. Every eye pushes m = identity (stereo_tape.cpp g_eye_left, and
// UpdateRightMatrix copies it and changes only o; the multiview variant selects the identity for
// view 0), so the two tails give the same bits except the sign of a zero and non-finite inputs
// (the argument and its host test: quest/stereo/k1_spirv.h). Everything else is emitted exactly as
// for affine_tail = false -- the same declarations (the push block keeps mat4 m at 64 and vec4 o at
// 128; the mat4 pointer / member index stay declared, unused), the same result ids per tail (the
// matrix ids are allocated and left undefined) -- so the module differs only in the tails and the
// NoContraction decorations (K1ProveTailOnly checks exactly that). false: byte-identical to before.
inline SpirvPatchStatus PatchVertexEyeMatrix(std::vector<uint32_t>& words, bool affine_tail = false) {
  enum : uint32_t {
    OpEntryPoint = 15, OpTypeInt = 21, OpTypeFloat = 22, OpTypeVector = 23, OpTypeMatrix = 24,
    OpTypeStruct = 30, OpTypePointer = 32, OpConstant = 43, OpFunction = 54, OpFunctionEnd = 56,
    OpVariable = 59, OpLoad = 61, OpStore = 62, OpAccessChain = 65, OpInBoundsAccessChain = 66,
    OpDecorate = 71, OpMemberDecorate = 72, OpMatrixTimesVector = 145, OpReturn = 253,
    OpUConvert = 113, OpSConvert = 114, OpBitcast = 124, OpShiftRightLogical = 194,
    OpConvertUToPtr = 120, OpIAdd = 128, OpFAdd = 129
  };
  constexpr uint32_t kStorageUniform = 2, kStorageOutput = 3, kStoragePushConstant = 9;
  constexpr uint32_t kDecorationBlock = 2, kDecorationColMajor = 5, kDecorationMatrixStride = 7,
                     kDecorationBuiltIn = 11, kDecorationBinding = 33, kDecorationOffset = 35;
  constexpr uint32_t kBuiltInPosition = 0, kExecutionModelVertex = 0;

  if (words.size() < 5 || words[0] != 0x07230203u) return SpirvPatchStatus::kInvalid;
  const uint32_t version = words[1];
  uint32_t bound = words[3];

  struct Inst {
    size_t at;
    uint32_t op, count;
  };
  std::vector<Inst> insts;
  for (size_t i = 5; i < words.size();) {
    const uint32_t count = words[i] >> 16, op = words[i] & 0xFFFFu;
    if (!count || i + count > words.size()) return SpirvPatchStatus::kInvalid;
    insts.push_back({i, op, count});
    i += count;
  }

  uint32_t entry_function = 0;
  size_t entry_point_index = SIZE_MAX;
  int entry_points = 0;
  uint32_t position_var = 0;                  // OpDecorate var BuiltIn Position
  uint32_t position_block = 0, position_member = 0;  // gl_PerVertex form
  uint32_t float_type = 0, vec4_type = 0, mat4_type = 0, int_type = 0;
  size_t vec4_index = SIZE_MAX, mat4_index = SIZE_MAX;
  size_t first_annotation = SIZE_MAX, first_function = SIZE_MAX;
  std::unordered_map<uint32_t, std::pair<uint32_t, uint32_t>> pointers;  // id -> storage, pointee
  std::unordered_map<uint32_t, std::pair<uint32_t, uint32_t>> variables; // id -> type, storage
  std::unordered_map<uint32_t, size_t> struct_index;                     // id -> inst index
  std::unordered_map<uint32_t, uint32_t> int_constants;                  // id -> value (int_type)
  std::unordered_map<uint32_t, uint32_t> bindings;                       // id -> binding
  std::vector<size_t> access_chains;
  std::unordered_map<uint32_t, uint32_t> any_constants;  // id -> low word (any int type)
  struct Def {
    uint32_t op, a, b;
  };
  std::unordered_map<uint32_t, Def> defs;  // conversions / shifts feeding register indices
  std::unordered_map<uint32_t, Def> adds;  // OpIAdd id -> operands
  std::unordered_map<uint32_t, uint32_t> loads;  // OpLoad id -> pointer
  std::vector<uint32_t> bda_addresses;            // OpConvertUToPtr address operands

  for (size_t k = 0; k < insts.size(); ++k) {
    const Inst& in = insts[k];
    const uint32_t* a = words.data() + in.at + 1;
    const uint32_t n = in.count - 1;
    switch (in.op) {
      case OpEntryPoint:
        ++entry_points;
        if (n >= 2 && a[0] == kExecutionModelVertex) {
          entry_function = a[1];
          entry_point_index = k;
        }
        break;
      case OpDecorate:
        if (first_annotation == SIZE_MAX) first_annotation = k;
        if (n >= 3 && a[1] == kDecorationBuiltIn && a[2] == kBuiltInPosition) position_var = a[0];
        if (n >= 3 && a[1] == kDecorationBinding) bindings[a[0]] = a[2];
        break;
      case OpMemberDecorate:
        if (first_annotation == SIZE_MAX) first_annotation = k;
        if (n >= 4 && a[2] == kDecorationBuiltIn && a[3] == kBuiltInPosition) {
          position_block = a[0];
          position_member = a[1];
        }
        break;
      case OpTypeFloat:
        if (n >= 2 && a[1] == 32 && !float_type) float_type = a[0];
        break;
      case OpTypeInt:
        if (n >= 3 && a[1] == 32 && !int_type) int_type = a[0];
        break;
      case OpTypeVector:
        if (n >= 3 && float_type && a[1] == float_type && a[2] == 4 && !vec4_type) {
          vec4_type = a[0];
          vec4_index = k;
        }
        break;
      case OpTypeMatrix:
        if (n >= 3 && vec4_type && a[1] == vec4_type && a[2] == 4 && !mat4_type) {
          mat4_type = a[0];
          mat4_index = k;
        }
        break;
      case OpTypeStruct:
        if (n >= 1) struct_index[a[0]] = k;
        break;
      case OpTypePointer:
        if (n >= 3) pointers[a[0]] = {a[1], a[2]};
        break;
      case OpConstant:
        if (n >= 3 && int_type && a[0] == int_type) int_constants[a[1]] = a[2];
        if (n >= 3) any_constants[a[1]] = a[2];
        break;
      case OpShiftRightLogical:
        if (n >= 4) defs[a[1]] = {in.op, a[2], a[3]};
        break;
      case OpUConvert:
      case OpSConvert:
      case OpBitcast:
        if (n >= 3) defs[a[1]] = {in.op, a[2], 0};
        if (in.op == OpBitcast && n >= 3) {  // DXC: Bitcast u64 -> PhysicalStorageBuffer pointer
          const auto p = pointers.find(a[0]);
          if (p != pointers.end() && p->second.first == 5349) bda_addresses.push_back(a[2]);
        }
        break;
      case OpVariable:
        if (n >= 3) variables[a[1]] = {a[0], a[2]};
        break;
      case OpFunction:
        if (first_function == SIZE_MAX) first_function = k;
        break;
      case OpAccessChain:
      case OpInBoundsAccessChain:
        access_chains.push_back(k);
        break;
      case OpIAdd:
        if (n >= 4) adds[a[1]] = {in.op, a[2], a[3]};
        break;
      case OpLoad:
        if (n >= 3) loads[a[1]] = a[2];
        break;
      case OpConvertUToPtr:
        if (n >= 3) bda_addresses.push_back(a[2]);
        break;
      default:
        break;
    }
  }
  if (entry_points != 1 || !entry_function) return SpirvPatchStatus::kNotVertex;
  if (!float_type || !vec4_type || !int_type || first_function == SIZE_MAX ||
      first_annotation == SIZE_MAX) {
    return SpirvPatchStatus::kUnsupported;
  }

  // Camera registers: constant-index reads of the vertex bank (binding 0).
  // The UBO rewrite indexes with (byte offset >> 4), the offset a constant
  // (often 64-bit, converted) for a fixed register.
  const auto resolve = [&](uint32_t id) -> int64_t {
    int64_t shift = 0;
    for (int depth = 0; depth < 8; ++depth) {
      const auto c = any_constants.find(id);
      if (c != any_constants.end()) return int64_t(c->second) >> shift;
      const auto d = defs.find(id);
      if (d == defs.end()) return -1;
      if (d->second.op == OpShiftRightLogical) {
        const auto amount = any_constants.find(d->second.b);
        if (amount == any_constants.end()) return -1;
        shift += amount->second;
      }
      id = d->second.a;
    }
    return -1;
  };
  bool camera = false;
  for (size_t k : access_chains) {
    const uint32_t* a = words.data() + insts[k].at + 1;
    if (insts[k].count < 6) continue;  // result type, result, base, idx0, idx1
    const auto var = variables.find(a[2]);
    if (var == variables.end() || var->second.second != kStorageUniform) continue;
    const auto binding = bindings.find(a[2]);
    if (binding == bindings.end() || binding->second != 0) continue;
    const int64_t reg = resolve(a[4]);
    if (reg >= 0 && reg < kProjectionRegisters) {
      camera = true;
      break;
    }
  }
  // Loads the UBO rewrite left as buffer-device-address reads:
  // ConvertUToPtr(IAdd(push.VertexShaderConstants, const byte offset)).
  if (!camera) {
    std::unordered_set<uint32_t> bank_chains;  // access chains to push member 0
    for (size_t k : access_chains) {
      const uint32_t* a = words.data() + insts[k].at + 1;
      if (insts[k].count != 5) continue;
      const auto var = variables.find(a[2]);
      if (var == variables.end() || var->second.second != kStoragePushConstant) continue;
      const auto index = any_constants.find(a[3]);
      if (index != any_constants.end() && index->second == 0) bank_chains.insert(a[1]);
    }
    for (uint32_t address : bda_addresses) {
      const auto add = adds.find(address);
      if (add == adds.end()) continue;
      for (int side = 0; side < 2 && !camera; ++side) {
        const uint32_t base = side ? add->second.b : add->second.a;
        const uint32_t offset = side ? add->second.a : add->second.b;
        const auto load = loads.find(base);
        if (load == loads.end() || !bank_chains.count(load->second)) continue;
        const int64_t bytes = resolve(offset);
        camera = bytes >= 0 && bytes < kProjectionRegisters * 16;
      }
      if (camera) break;
    }
  }
  if (!camera) return SpirvPatchStatus::kNoCamera;

  // Position: a plain Output vec4 variable, or a member of an Output block.
  uint32_t position_block_var = 0;
  if (position_var) {
    const auto v = variables.find(position_var);
    if (v == variables.end() || v->second.second != kStorageOutput) return SpirvPatchStatus::kNoPosition;
    const auto p = pointers.find(v->second.first);
    if (p == pointers.end() || p->second.second != vec4_type) return SpirvPatchStatus::kNoPosition;
  } else if (position_block) {
    for (const auto& [id, info] : variables) {
      const auto p = pointers.find(info.first);
      if (info.second == kStorageOutput && p != pointers.end() && p->second.second == position_block) {
        position_block_var = id;
      }
    }
    if (!position_block_var) return SpirvPatchStatus::kNoPosition;
  } else {
    return SpirvPatchStatus::kNoPosition;
  }

  // The push-constant block (or a new one).
  uint32_t push_var = 0, push_struct = 0;
  for (const auto& [id, info] : variables) {
    if (info.second != kStoragePushConstant) continue;
    const auto p = pointers.find(info.first);
    if (p != pointers.end() && struct_index.count(p->second.second)) {
      push_var = id;
      push_struct = p->second.second;
    }
  }

  std::vector<uint32_t> before_struct;   // emitted right before the push struct
  std::vector<uint32_t> types_tail;      // emitted right before the first function
  std::vector<uint32_t> annotations;     // emitted before the first annotation
  auto emit = [](std::vector<uint32_t>& out, std::initializer_list<uint32_t> ws) {
    out.push_back((uint32_t(ws.size()) << 16) | *ws.begin());
    bool first = true;
    for (uint32_t w : ws) {
      if (first) {
        first = false;
        continue;
      }
      out.push_back(w);
    }
  };
  const size_t push_struct_at = push_struct ? struct_index[push_struct] : SIZE_MAX;
  if (!mat4_type) {
    mat4_type = bound++;
    if (push_struct) {
      if (vec4_index > push_struct_at) return SpirvPatchStatus::kUnsupported;
      emit(before_struct, {OpTypeMatrix, mat4_type, vec4_type, 4});
    } else {
      emit(types_tail, {OpTypeMatrix, mat4_type, vec4_type, 4});
    }
  } else if (push_struct && mat4_index > push_struct_at) {
    return SpirvPatchStatus::kUnsupported;
  }
  uint32_t member = 0;
  if (!push_struct) {
    push_struct = bound++;
    const uint32_t struct_ptr = bound++;
    push_var = bound++;
    emit(types_tail, {OpTypeStruct, push_struct, mat4_type, vec4_type});
    emit(types_tail, {OpTypePointer, struct_ptr, kStoragePushConstant, push_struct});
    emit(types_tail, {OpVariable, struct_ptr, push_var, kStoragePushConstant});
    emit(annotations, {OpDecorate, push_struct, kDecorationBlock});
  } else {
    member = insts[push_struct_at].count - 2;  // existing member count
  }
  emit(annotations, {OpMemberDecorate, push_struct, member, kDecorationOffset, kEyeMatrixOffset});
  emit(annotations, {OpMemberDecorate, push_struct, member, kDecorationColMajor});
  emit(annotations, {OpMemberDecorate, push_struct, member, kDecorationMatrixStride, 16});
  emit(annotations, {OpMemberDecorate, push_struct, member + 1, kDecorationOffset, kEyeClipOffsetOffset});

  uint32_t member_constant = 0, offset_constant = 0, zero_constant = 0;
  for (const auto& [id, value] : int_constants) {
    if (value == member && !member_constant) member_constant = id;
    if (value == member + 1 && !offset_constant) offset_constant = id;
    if (value == position_member && !zero_constant) zero_constant = id;
  }
  if (!member_constant) {
    member_constant = bound++;
    emit(types_tail, {OpConstant, int_type, member_constant, member});
  }
  if (!offset_constant) {
    offset_constant = bound++;
    emit(types_tail, {OpConstant, int_type, offset_constant, member + 1});
  }
  if (position_block_var && !zero_constant) {
    zero_constant = bound++;
    emit(types_tail, {OpConstant, int_type, zero_constant, position_member});
  }
  uint32_t mat4_pointer = 0, vec4_output_pointer = 0, vec4_push_pointer = 0;
  for (const auto& [id, info] : pointers) {
    if (info.first == kStoragePushConstant && info.second == mat4_type) mat4_pointer = id;
    if (info.first == kStorageOutput && info.second == vec4_type) vec4_output_pointer = id;
    if (info.first == kStoragePushConstant && info.second == vec4_type) vec4_push_pointer = id;
  }
  if (!mat4_pointer) {
    mat4_pointer = bound++;
    emit(types_tail, {OpTypePointer, mat4_pointer, kStoragePushConstant, mat4_type});
  }
  if (!vec4_push_pointer) {
    vec4_push_pointer = bound++;
    emit(types_tail, {OpTypePointer, vec4_push_pointer, kStoragePushConstant, vec4_type});
  }
  if (position_block_var && !vec4_output_pointer) {
    vec4_output_pointer = bound++;
    emit(types_tail, {OpTypePointer, vec4_output_pointer, kStorageOutput, vec4_type});
  }

  // K1-S: the FAdd result id of each tail is known before the rebuild (the ids below are allocated
  // in a fixed order per OpReturn of the entry function), so its NoContraction decoration goes with
  // the other annotations. Nothing is allocated here: the ids are the ones the loop allocates.
  if (affine_tail) {
    constexpr uint32_t kDecorationNoContraction = 42;
    const uint32_t stride = 7 + (position_block_var ? 1u : 0u);  // value..shifted (7) + block target
    uint32_t next = bound;
    bool entry = false;
    for (const Inst& in : insts) {
      if (in.op == OpFunction && words[in.at + 2] == entry_function) entry = true;
      if (entry && in.op == OpReturn) {
        emit(annotations, {OpDecorate, next + 6, kDecorationNoContraction});
        next += stride;
      }
      if (in.op == OpFunctionEnd) entry = false;
    }
  }

  // Rebuild the module.
  std::vector<uint32_t> out;
  out.reserve(words.size() + 64);
  out.insert(out.end(), words.begin(), words.begin() + 5);
  bool in_entry = false;
  uint32_t patched_returns = 0;
  const bool add_interface = version >= 0x00010400u && push_var && !variables.count(push_var);
  for (size_t k = 0; k < insts.size(); ++k) {
    const Inst& in = insts[k];
    if (k == first_annotation) out.insert(out.end(), annotations.begin(), annotations.end());
    if (k == first_function) out.insert(out.end(), types_tail.begin(), types_tail.end());
    if (k == push_struct_at) out.insert(out.end(), before_struct.begin(), before_struct.end());
    if (in.op == OpFunction && words[in.at + 2] == entry_function) in_entry = true;
    if (in_entry && in.op == OpReturn) {
      const uint32_t value = bound++, chain = bound++, matrix = bound++, result = bound++;
      const uint32_t offset_chain = bound++, offset = bound++, shifted = bound++;
      uint32_t target = position_var;
      if (position_block_var) {
        target = bound++;
        emit(out, {OpAccessChain, vec4_output_pointer, target, position_block_var, zero_constant});
      }
      emit(out, {OpLoad, vec4_type, value, target});
      if (!affine_tail) {
        emit(out, {OpAccessChain, mat4_pointer, chain, push_var, member_constant});
        emit(out, {OpLoad, mat4_type, matrix, chain});
        emit(out, {OpMatrixTimesVector, vec4_type, result, matrix, value});
      }
      emit(out, {OpAccessChain, vec4_push_pointer, offset_chain, push_var, offset_constant});
      emit(out, {OpLoad, vec4_type, offset, offset_chain});
      emit(out, {OpFAdd, vec4_type, shifted, affine_tail ? value : result, offset});  // K1-S: p + o
      emit(out, {OpStore, target, shifted});
      ++patched_returns;
    }
    if (in.op == OpFunctionEnd) in_entry = false;
    if (k == push_struct_at && member) {
      // The existing push struct with the matrix and the offset appended.
      out.push_back(((in.count + 2) << 16) | OpTypeStruct);
      out.insert(out.end(), words.begin() + in.at + 1, words.begin() + in.at + in.count);
      out.push_back(mat4_type);
      out.push_back(vec4_type);
      continue;
    }
    if (k == entry_point_index && add_interface) {
      out.push_back(((in.count + 1) << 16) | OpEntryPoint);
      out.insert(out.end(), words.begin() + in.at + 1, words.begin() + in.at + in.count);
      out.push_back(push_var);
      continue;
    }
    out.insert(out.end(), words.begin() + in.at, words.begin() + in.at + in.count);
  }
  if (!patched_returns) return SpirvPatchStatus::kUnsupported;
  out[3] = bound;
  words = std::move(out);
  return SpirvPatchStatus::kPatched;
}

// Per-eye camera position.
//
// RAGE keeps gViewInverse in c12..c15 (rows right, up, -front, position).
// Lighting, specular and fog use c15 as the camera position, e.g. the light
// volume ray `world - gViewInverse[3]`. Every whole-register load of c15 from
// the stage's own bank (UBO binding 0/1, or a leftover BDA read of
// push.Vertex/PixelShaderConstants + 240) becomes
//   c15 + c12 * k
// with k a vec4 push member (VS at offset 144, PS at 160). Native draws push
// k = 0; the right-eye replay pushes (ipd, ipd, ipd, 0), which moves the
// camera `ipd` metres along its own right vector, read from the same draw's
// constants (no frame-pairing error).
constexpr uint32_t kEyeCameraOffsetVertex = 144, kEyeCameraOffsetPixel = 160;
constexpr uint32_t kEyeBlockSize = 112;  // bytes 64..176: mat4 m, vec4 o, VS k, PS k

struct CameraPatchResult {
  SpirvPatchStatus status = SpirvPatchStatus::kInvalid;
  uint32_t loads = 0;  // c15 loads rewritten
};

inline CameraPatchResult PatchEyeCameraPosition(std::vector<uint32_t>& words, bool vertex) {
  enum : uint32_t {
    OpEntryPoint = 15, OpTypeInt = 21, OpTypeFloat = 22, OpTypeVector = 23, OpTypeStruct = 30,
    OpTypePointer = 32, OpConstant = 43, OpFunction = 54, OpVariable = 59, OpLoad = 61,
    OpAccessChain = 65, OpInBoundsAccessChain = 66, OpDecorate = 71, OpMemberDecorate = 72,
    OpUConvert = 113, OpSConvert = 114, OpConvertUToPtr = 120, OpBitcast = 124, OpIAdd = 128,
    OpFAdd = 129, OpFMul = 133, OpShiftRightLogical = 194
  };
  constexpr uint32_t kStorageUniform = 2, kStoragePushConstant = 9;
  constexpr uint32_t kDecorationBlock = 2, kDecorationBinding = 33, kDecorationOffset = 35;
  constexpr uint32_t kExecutionModelVertex = 0, kExecutionModelFragment = 4;
  CameraPatchResult result;

  if (words.size() < 5 || words[0] != 0x07230203u) return result;
  const uint32_t version = words[1];
  uint32_t bound = words[3];
  struct Inst {
    size_t at;
    uint32_t op, count;
  };
  std::vector<Inst> insts;
  for (size_t i = 5; i < words.size();) {
    const uint32_t count = words[i] >> 16, op = words[i] & 0xFFFFu;
    if (!count || i + count > words.size()) return result;
    insts.push_back({i, op, count});
    i += count;
  }

  const uint32_t model = vertex ? kExecutionModelVertex : kExecutionModelFragment;
  const uint32_t bank_member = vertex ? 0 : 1;   // NativePushConstants{vertex, pixel, shared}
  const uint32_t bank_binding = vertex ? 0 : 1;  // RewriteSpirvConstantBankToUbo
  size_t entry_point_index = SIZE_MAX;
  int entry_points = 0;
  uint32_t float_type = 0, vec4_type = 0, int_type = 0;
  size_t vec4_index = SIZE_MAX, first_annotation = SIZE_MAX, first_function = SIZE_MAX;
  std::unordered_map<uint32_t, std::pair<uint32_t, uint32_t>> pointers;   // id -> storage, pointee
  std::unordered_map<uint32_t, std::pair<uint32_t, uint32_t>> variables;  // id -> type, storage
  std::unordered_map<uint32_t, size_t> struct_index;
  std::unordered_map<uint32_t, uint32_t> int_constants;  // int_type constants: id -> value
  std::unordered_map<uint32_t, uint32_t> any_constants;  // id -> low word
  std::unordered_map<uint32_t, uint32_t> bindings;
  std::unordered_map<uint32_t, uint32_t> int_widths;  // integer type id -> bits
  std::unordered_map<uint32_t, size_t> global_index;  // pointer type / global variable -> inst
  struct Def {
    uint32_t op, a, b, type;
  };
  std::unordered_map<uint32_t, Def> defs;    // conversions / shifts
  std::unordered_map<uint32_t, Def> adds;    // OpIAdd
  std::unordered_map<uint32_t, size_t> chains, converts, loads;  // id -> inst index

  for (size_t k = 0; k < insts.size(); ++k) {
    const Inst& in = insts[k];
    const uint32_t* a = words.data() + in.at + 1;
    const uint32_t n = in.count - 1;
    switch (in.op) {
      case OpEntryPoint:
        ++entry_points;
        if (n >= 2 && a[0] == model) entry_point_index = k;
        break;
      case OpDecorate:
        if (first_annotation == SIZE_MAX) first_annotation = k;
        if (n >= 3 && a[1] == kDecorationBinding) bindings[a[0]] = a[2];
        break;
      case OpMemberDecorate:
        if (first_annotation == SIZE_MAX) first_annotation = k;
        break;
      case OpTypeFloat:
        if (n >= 2 && a[1] == 32 && !float_type) float_type = a[0];
        break;
      case OpTypeInt:
        if (n >= 3 && a[1] == 32 && !int_type) int_type = a[0];
        if (n >= 3) int_widths[a[0]] = a[1];
        break;
      case OpTypeVector:
        if (n >= 3 && float_type && a[1] == float_type && a[2] == 4 && !vec4_type) {
          vec4_type = a[0];
          vec4_index = k;
        }
        break;
      case OpTypeStruct:
        if (n >= 1) struct_index[a[0]] = k;
        break;
      case OpTypePointer:
        if (n >= 3) pointers[a[0]] = {a[1], a[2]};
        if (n >= 3) global_index[a[0]] = k;
        break;
      case OpConstant:
        if (n >= 3 && int_type && a[0] == int_type) int_constants[a[1]] = a[2];
        if (n >= 3) any_constants[a[1]] = a[2];
        break;
      case OpShiftRightLogical:
        if (n >= 4) defs[a[1]] = {in.op, a[2], a[3], a[0]};
        break;
      case OpUConvert:
      case OpSConvert:
      case OpBitcast:
        if (n >= 3) defs[a[1]] = {in.op, a[2], 0, a[0]};
        if (in.op == OpBitcast && n >= 3) {  // DXC: Bitcast u64 -> PhysicalStorageBuffer pointer
          const auto p = pointers.find(a[0]);
          if (p != pointers.end() && p->second.first == 5349) converts[a[1]] = k;
        }
        break;
      case OpIAdd:
        if (n >= 4) adds[a[1]] = {in.op, a[2], a[3], a[0]};
        break;
      case OpVariable:
        if (n >= 3) variables[a[1]] = {a[0], a[2]};
        if (n >= 3 && first_function == SIZE_MAX) global_index[a[1]] = k;
        break;
      case OpFunction:
        if (first_function == SIZE_MAX) first_function = k;
        break;
      case OpAccessChain:
      case OpInBoundsAccessChain:
        if (n >= 3) chains[a[1]] = k;
        break;
      case OpConvertUToPtr:
        if (n >= 3) converts[a[1]] = k;
        break;
      case OpLoad:
        if (n >= 3) loads[a[1]] = k;
        break;
      default:
        break;
    }
  }
  if (entry_points != 1 || entry_point_index == SIZE_MAX) {
    result.status = SpirvPatchStatus::kNotVertex;
    return result;
  }
  if (!float_type || !vec4_type || !int_type || first_function == SIZE_MAX ||
      first_annotation == SIZE_MAX) {
    result.status = SpirvPatchStatus::kUnsupported;
    return result;
  }
  const auto resolve = [&](uint32_t id) -> int64_t {
    int64_t shift = 0;
    for (int depth = 0; depth < 8; ++depth) {
      const auto c = any_constants.find(id);
      if (c != any_constants.end()) return int64_t(c->second) >> shift;
      const auto d = defs.find(id);
      if (d == defs.end()) return -1;
      if (d->second.op == OpShiftRightLogical) {
        const auto amount = any_constants.find(d->second.b);
        if (amount == any_constants.end()) return -1;
        shift += amount->second;
      }
      id = d->second.a;
    }
    return -1;
  };

  uint32_t push_var = 0, push_struct = 0;
  for (const auto& [id, info] : variables) {
    if (info.second != kStoragePushConstant) continue;
    const auto p = pointers.find(info.first);
    if (p != pointers.end() && struct_index.count(p->second.second)) {
      push_var = id;
      push_struct = p->second.second;
    }
  }

  // c15 loads of this stage's bank.
  struct Target {
    bool ubo;
    uint32_t pointer_type;  // UBO: access chain type; BDA: ConvertUToPtr type
    uint32_t base;          // UBO: bank variable; BDA: loaded bank address
    uint32_t member;        // UBO: first chain index (block member)
    uint32_t address_type;  // BDA: integer type of the address
  };
  std::unordered_map<size_t, Target> targets;  // load inst index -> target
  for (const auto& [id, k] : loads) {
    const uint32_t* a = words.data() + insts[k].at + 1;
    if (a[0] != vec4_type) continue;
    const uint32_t pointer = a[2];
    if (const auto c = chains.find(pointer); c != chains.end()) {
      const Inst& chain = insts[c->second];
      const uint32_t* ca = words.data() + chain.at + 1;
      if (chain.count != 6) continue;
      const auto var = variables.find(ca[2]);
      if (var == variables.end() || var->second.second != kStorageUniform) continue;
      const auto binding = bindings.find(ca[2]);
      if (binding == bindings.end() || binding->second != bank_binding) continue;
      if (resolve(ca[4]) != 15) continue;
      targets[k] = {true, ca[0], ca[2], ca[3], 0};
    } else if (const auto v = converts.find(pointer); v != converts.end() && push_var) {
      const uint32_t* va = words.data() + insts[v->second].at + 1;
      const auto add = adds.find(va[2]);
      if (add == adds.end()) continue;
      for (int side = 0; side < 2; ++side) {
        const uint32_t base = side ? add->second.b : add->second.a;
        const uint32_t offset = side ? add->second.a : add->second.b;
        const auto base_load = loads.find(base);
        if (base_load == loads.end()) continue;
        const auto bc = chains.find(words[insts[base_load->second].at + 3]);
        if (bc == chains.end() || insts[bc->second].count != 5) continue;
        const uint32_t* ba = words.data() + insts[bc->second].at + 1;
        const auto index = any_constants.find(ba[3]);
        if (ba[2] != push_var || index == any_constants.end() || index->second != bank_member)
          continue;
        if (resolve(offset) != 15 * 16) continue;
        targets[k] = {false, va[0], base, 0, add->second.type};
        break;
      }
    }
  }
  if (targets.empty()) {
    result.status = SpirvPatchStatus::kNoCamera;
    return result;
  }

  std::vector<uint32_t> types_tail, annotations;
  auto emit = [](std::vector<uint32_t>& out, std::initializer_list<uint32_t> ws) {
    out.push_back((uint32_t(ws.size()) << 16) | *ws.begin());
    bool first = true;
    for (uint32_t w : ws) {
      if (first) {
        first = false;
        continue;
      }
      out.push_back(w);
    }
  };
  const size_t push_struct_at = push_struct ? struct_index[push_struct] : SIZE_MAX;
  // DXC often declares the push struct (three u64) before any float type.
  // The widened struct needs vec4 declared first, so the struct, its pointer
  // types and the push variable move to right after the vec4 declaration.
  std::vector<size_t> moved;
  if (push_struct && vec4_index > push_struct_at) {
    moved.push_back(push_struct_at);
    for (const auto& [id, info] : pointers) {
      if (info.second == push_struct) moved.push_back(global_index[id]);
    }
    moved.push_back(global_index[push_var]);
    // Declarations already after vec4 stay where they are.
    moved.erase(std::remove_if(moved.begin(), moved.end(), [&](size_t k) { return k > vec4_index; }),
                moved.end());
    std::sort(moved.begin(), moved.end());
  }
  uint32_t member = 0;
  bool new_push = false;
  if (!push_struct) {
    new_push = true;
    push_struct = bound++;
    const uint32_t struct_ptr = bound++;
    push_var = bound++;
    emit(types_tail, {OpTypeStruct, push_struct, vec4_type});
    emit(types_tail, {OpTypePointer, struct_ptr, kStoragePushConstant, push_struct});
    emit(types_tail, {OpVariable, struct_ptr, push_var, kStoragePushConstant});
    emit(annotations, {OpDecorate, push_struct, kDecorationBlock});
  } else {
    member = insts[push_struct_at].count - 2;
  }
  emit(annotations, {OpMemberDecorate, push_struct, member, kDecorationOffset,
                     vertex ? kEyeCameraOffsetVertex : kEyeCameraOffsetPixel});

  const auto int_constant = [&](uint32_t value) {
    for (const auto& [id, v] : int_constants) {
      if (v == value) return id;
    }
    const uint32_t id = bound++;
    emit(types_tail, {OpConstant, int_type, id, value});
    int_constants[id] = value;
    return id;
  };
  const uint32_t member_constant = int_constant(member);
  const uint32_t twelve = int_constant(12);
  uint32_t vec4_push_pointer = 0;
  for (const auto& [id, info] : pointers) {
    if (info.first == kStoragePushConstant && info.second == vec4_type) vec4_push_pointer = id;
  }
  if (!vec4_push_pointer) {
    vec4_push_pointer = bound++;
    emit(types_tail, {OpTypePointer, vec4_push_pointer, kStoragePushConstant, vec4_type});
  }
  std::unordered_map<uint32_t, uint32_t> address_192;  // address type -> constant 192
  for (const auto& [k, t] : targets) {
    if (!t.ubo && !address_192.count(t.address_type)) {
      const uint32_t id = bound++;
      if (int_widths[t.address_type] == 64) {
        emit(types_tail, {OpConstant, t.address_type, id, 192, 0});
      } else {
        emit(types_tail, {OpConstant, t.address_type, id, 192});
      }
      address_192[t.address_type] = id;
    }
  }

  std::vector<uint32_t> out;
  out.reserve(words.size() + targets.size() * 32 + 64);
  out.insert(out.end(), words.begin(), words.begin() + 5);
  const bool add_interface = version >= 0x00010400u && new_push;
  const auto copy = [&](size_t k) {
    const Inst& in = insts[k];
    if (k == push_struct_at && member) {
      out.push_back(((in.count + 1) << 16) | OpTypeStruct);
      out.insert(out.end(), words.begin() + in.at + 1, words.begin() + in.at + in.count);
      out.push_back(vec4_type);
    } else {
      out.insert(out.end(), words.begin() + in.at, words.begin() + in.at + in.count);
    }
  };
  for (size_t k = 0; k < insts.size(); ++k) {
    const Inst& in = insts[k];
    if (k == first_annotation) out.insert(out.end(), annotations.begin(), annotations.end());
    if (k == first_function) out.insert(out.end(), types_tail.begin(), types_tail.end());
    if (std::find(moved.begin(), moved.end(), k) != moved.end()) continue;
    if (k == push_struct_at && member) {
      copy(k);
      continue;
    }
    if (k == vec4_index && !moved.empty()) {
      copy(k);
      for (size_t m : moved) copy(m);
      continue;
    }
    if (k == entry_point_index && add_interface) {
      out.push_back(((in.count + 1) << 16) | OpEntryPoint);
      out.insert(out.end(), words.begin() + in.at + 1, words.begin() + in.at + in.count);
      out.push_back(push_var);
      continue;
    }
    const auto t = targets.find(k);
    if (t == targets.end()) {
      out.insert(out.end(), words.begin() + in.at, words.begin() + in.at + in.count);
      continue;
    }
    // %orig = OpLoad c15  ->  %c15 = OpLoad c15; %c12 = OpLoad c12; %k = push;
    //                         %orig = c15 + c12 * k
    const uint32_t* a = words.data() + in.at + 1;
    const uint32_t original = a[1], c15 = bound++, c12 = bound++, c12_pointer = bound++;
    const uint32_t k_pointer = bound++, k_value = bound++, delta = bound++;
    out.push_back(words[in.at]);
    out.push_back(a[0]);
    out.push_back(c15);
    out.insert(out.end(), words.begin() + in.at + 3, words.begin() + in.at + in.count);
    if (t->second.ubo) {
      emit(out, {OpAccessChain, t->second.pointer_type, c12_pointer, t->second.base,
                 t->second.member, twelve});
    } else {
      const uint32_t address = bound++;
      emit(out, {OpIAdd, t->second.address_type, address, t->second.base,
                 address_192[t->second.address_type]});
      emit(out, {OpConvertUToPtr, t->second.pointer_type, c12_pointer, address});
    }
    out.push_back((in.count << 16) | OpLoad);  // same memory operands as the c15 load
    out.push_back(vec4_type);
    out.push_back(c12);
    out.push_back(c12_pointer);
    out.insert(out.end(), words.begin() + in.at + 4, words.begin() + in.at + in.count);
    emit(out, {OpAccessChain, vec4_push_pointer, k_pointer, push_var, member_constant});
    emit(out, {OpLoad, vec4_type, k_value, k_pointer});
    emit(out, {OpFMul, vec4_type, delta, c12, k_value});
    emit(out, {OpFAdd, vec4_type, original, c15, delta});
    ++result.loads;
  }
  out[3] = bound;
  words = std::move(out);
  result.status = SpirvPatchStatus::kPatched;
  return result;
}


// Multiview variant of a patched guest shader. The eye block (push constants at 64..176: mat4
// m, vec4 o, VS k, PS k) holds the right eye's values in a multiview scope; view 0 (the left
// eye) must see the neutral values the left eye pushes otherwise (identity m, zero o and k).
// Every load of an eye-block member becomes
//   value = ViewIndex != 0 ? load: neutral
// (OpSelect per vec4 column: bit-exact to the single-view eyes). Adds the
// MultiView capability, SPV_KHR_multiview and a ViewIndex input. False when
// the module reads no eye-block member (it renders both views identically).
// K1-S (PatchVertexEyeMatrix affine_tail): the tail loads only o (offset 128), never m, so
// only that load gets a select (view 0: the zero vector, as the left eye pushes); nothing here
// depends on the tail's form (host test quest/m28/tests/k1_tests.cpp runs it on both forms).
inline bool MakeMultiviewVariant(std::vector<uint32_t>& words) {
  enum : uint32_t {
    OpExtension = 10, OpEntryPoint = 15, OpCapability = 17, OpTypeBool = 20, OpTypeInt = 21,
    OpTypeFloat = 22, OpTypeVector = 23, OpTypeMatrix = 24, OpTypePointer = 32, OpConstant = 43,
    OpConstantComposite = 44, OpConstantNull = 46, OpFunction = 54, OpVariable = 59, OpLoad = 61,
    OpAccessChain = 65, OpInBoundsAccessChain = 66, OpDecorate = 71, OpMemberDecorate = 72,
    OpCompositeConstruct = 80, OpCompositeExtract = 81, OpINotEqual = 171, OpSelect = 169
  };
  constexpr uint32_t kCapabilityMultiView = 4439, kBuiltInViewIndex = 4440, kDecorationBuiltIn = 11,
                     kDecorationFlat = 14, kDecorationOffset = 35, kStorageInput = 1,
                     kStoragePushConstant = 9, kExecutionModelFragment = 4;
  if (words.size() < 5 || words[0] != 0x07230203u) return false;
  uint32_t bound = words[3];
  struct Inst {
    size_t at;
    uint32_t op, count;
  };
  std::vector<Inst> insts;
  for (size_t i = 5; i < words.size();) {
    const uint32_t count = words[i] >> 16, op = words[i] & 0xFFFFu;
    if (!count || i + count > words.size()) return false;
    insts.push_back({i, op, count});
    i += count;
  }
  uint32_t bool_type = 0, int_type = 0, float_type = 0, vec4_type = 0, bvec4_type = 0,
           mat4_type = 0, int_input_ptr = 0;
  size_t last_capability = SIZE_MAX, first_annotation = SIZE_MAX, first_function = SIZE_MAX,
         entry_point = SIZE_MAX;
  bool has_capability = false, has_extension = false, fragment = false;
  std::unordered_map<uint32_t, uint32_t> int_constants;           // id -> value (any int32)
  std::unordered_set<uint32_t> int32_types;
  std::unordered_map<uint32_t, uint32_t> pointer_pointee;         // pointer type -> pointee
  std::unordered_map<uint32_t, uint32_t> pointer_storage;         // pointer type -> storage
  std::unordered_map<uint64_t, uint32_t> member_offsets;          // struct << 32 | member -> offset
  uint32_t push_var = 0, push_struct = 0;
  for (size_t k = 0; k < insts.size(); ++k) {
    const Inst& in = insts[k];
    const uint32_t* w = &words[in.at];
    switch (in.op) {
      case OpCapability:
        last_capability = k;
        has_capability |= w[1] == kCapabilityMultiView;
        break;
      case OpExtension: {
        const char* name = reinterpret_cast<const char*>(w + 1);
        has_extension |= std::strncmp(name, "SPV_KHR_multiview", (in.count - 1) * 4) == 0;
        break;
      }
      case OpEntryPoint:
        if (entry_point == SIZE_MAX) {
          entry_point = k;
          fragment = w[1] == kExecutionModelFragment;
        }
        break;
      case OpDecorate:
      case OpMemberDecorate:
        if (first_annotation == SIZE_MAX) first_annotation = k;
        if (in.op == OpMemberDecorate && in.count >= 5 && w[3] == kDecorationOffset)
          member_offsets[(uint64_t(w[1]) << 32) | w[2]] = w[4];
        break;
      case OpTypeBool: bool_type = w[1]; break;
      case OpTypeInt:
        if (w[2] == 32) {
          int32_types.insert(w[1]);
          if (!int_type || w[3] == 1) int_type = w[1];
        }
        break;
      case OpTypeFloat:
        if (w[2] == 32) float_type = w[1];
        break;
      case OpTypeVector:
        if (w[3] == 4 && w[2] == float_type && float_type) vec4_type = w[1];
        if (w[3] == 4 && w[2] == bool_type && bool_type) bvec4_type = w[1];
        break;
      case OpTypeMatrix:
        if (w[3] == 4 && w[2] == vec4_type && vec4_type) mat4_type = w[1];
        break;
      case OpTypePointer:
        pointer_pointee[w[1]] = w[3];
        pointer_storage[w[1]] = w[2];
        if (w[2] == kStorageInput && w[3] == int_type && int_type) int_input_ptr = w[1];
        break;
      case OpConstant:
        if (int32_types.count(w[1]) && in.count >= 4) int_constants[w[2]] = w[3];
        break;
      case OpVariable:
        if (w[3] == kStoragePushConstant && !push_var) {
          push_var = w[2];
          push_struct = pointer_pointee[w[1]];
        }
        break;
      case OpFunction:
        if (first_function == SIZE_MAX) first_function = k;
        break;
      default: break;
    }
  }
  if (!push_var || !float_type || !vec4_type || entry_point == SIZE_MAX ||
      first_function == SIZE_MAX || first_annotation == SIZE_MAX || last_capability == SIZE_MAX)
    return false;
  // Eye-block chains and their loads.
  std::unordered_map<uint32_t, uint32_t> chain_offset;  // access chain id -> member offset
  std::unordered_map<size_t, uint32_t> loads;           // instruction index -> member offset
  for (size_t k = first_function; k < insts.size(); ++k) {
    const Inst& in = insts[k];
    const uint32_t* w = &words[in.at];
    if ((in.op == OpAccessChain || in.op == OpInBoundsAccessChain) && in.count == 5 &&
        w[3] == push_var) {
      auto c = int_constants.find(w[4]);
      if (c == int_constants.end()) continue;
      auto o = member_offsets.find((uint64_t(push_struct) << 32) | c->second);
      if (o == member_offsets.end()) continue;
      if (o->second == 64 || o->second == 128 || o->second == 144 || o->second == 160)
        chain_offset[w[2]] = o->second;
    } else if (in.op == OpLoad && in.count >= 4) {
      auto c = chain_offset.find(w[3]);
      if (c == chain_offset.end()) continue;
      if (c->second == 64 ? (w[1] != mat4_type || !mat4_type) : w[1] != vec4_type) return false;
      loads[k] = c->second;
    }
  }
  if (loads.empty()) return false;

  std::vector<uint32_t> types;  // new declarations, before the first function
  auto emit = [](std::vector<uint32_t>& out, std::initializer_list<uint32_t> inst) {
    out.push_back(uint32_t(inst.size()) << 16 | *inst.begin());
    bool first = true;
    for (uint32_t v : inst) {
      if (first) { first = false; continue; }
      out.push_back(v);
    }
  };
  if (!bool_type) { bool_type = bound++; emit(types, {OpTypeBool, bool_type}); }
  if (!int_type) { int_type = bound++; emit(types, {OpTypeInt, int_type, 32, 1}); }
  if (!bvec4_type) { bvec4_type = bound++; emit(types, {OpTypeVector, bvec4_type, bool_type, 4}); }
  if (!int_input_ptr) {
    int_input_ptr = bound++;
    emit(types, {OpTypePointer, int_input_ptr, kStorageInput, int_type});
  }
  const uint32_t view_index = bound++;
  emit(types, {OpVariable, int_input_ptr, view_index, kStorageInput});
  const uint32_t int_zero = bound++, f0 = bound++, f1 = bound++, vec4_zero = bound++;
  emit(types, {OpConstant, int_type, int_zero, 0});
  emit(types, {OpConstant, float_type, f0, 0});
  emit(types, {OpConstant, float_type, f1, 0x3F800000u});
  emit(types, {OpConstantNull, vec4_type, vec4_zero});
  uint32_t columns[4] = {};
  for (uint32_t c = 0; c < 4; ++c) {
    columns[c] = bound++;
    emit(types, {OpConstantComposite, vec4_type, columns[c], c == 0 ? f1 : f0, c == 1 ? f1 : f0,
                 c == 2 ? f1 : f0, c == 3 ? f1 : f0});
  }

  std::vector<uint32_t> out;
  out.reserve(words.size() + 64 + loads.size() * 24);
  out.insert(out.end(), words.begin(), words.begin() + 5);
  for (size_t k = 0; k < insts.size(); ++k) {
    const Inst& in = insts[k];
    const uint32_t* w = &words[in.at];
    if (k == first_annotation) {
      emit(out, {OpDecorate, view_index, kDecorationBuiltIn, kBuiltInViewIndex});
      if (fragment) emit(out, {OpDecorate, view_index, kDecorationFlat});
    }
    if (k == first_function) out.insert(out.end(), types.begin(), types.end());
    if (k == entry_point) {
      out.push_back(((in.count + 1) << 16) | OpEntryPoint);
      out.insert(out.end(), w + 1, w + in.count);
      out.push_back(view_index);
      continue;
    }
    auto l = loads.find(k);
    if (l != loads.end()) {
      const uint32_t type = w[1], result = w[2], loaded = bound++;
      out.push_back((in.count << 16) | OpLoad);
      out.push_back(type);
      out.push_back(loaded);
      out.insert(out.end(), w + 3, w + in.count);
      const uint32_t index = bound++, right = bound++, cond = bound++;
      emit(out, {OpLoad, int_type, index, view_index});
      emit(out, {OpINotEqual, bool_type, right, index, int_zero});
      emit(out, {OpCompositeConstruct, bvec4_type, cond, right, right, right, right});
      if (l->second == 64) {
        uint32_t picked[4];
        for (uint32_t c = 0; c < 4; ++c) {
          const uint32_t column = bound++;
          picked[c] = bound++;
          emit(out, {OpCompositeExtract, vec4_type, column, loaded, c});
          emit(out, {OpSelect, vec4_type, picked[c], cond, column, columns[c]});
        }
        emit(out, {OpCompositeConstruct, type, result, picked[0], picked[1], picked[2], picked[3]});
      } else {
        emit(out, {OpSelect, vec4_type, result, cond, loaded, vec4_zero});
      }
      continue;
    }
    out.insert(out.end(), words.begin() + in.at, words.begin() + in.at + in.count);
    if (k == last_capability) {
      if (!has_capability) emit(out, {OpCapability, kCapabilityMultiView});
      if (!has_extension) {
        static const char kName[] = "SPV_KHR_multiview";  // 17 chars + NUL = 18 -> 5 words
        uint32_t name[5] = {};
        std::memcpy(name, kName, sizeof(kName));
        out.push_back((6u << 16) | OpExtension);
        out.insert(out.end(), name, name + 5);
      }
    }
  }
  out[3] = bound;
  words = std::move(out);
  return true;
}

}  // namespace quest_stereo
