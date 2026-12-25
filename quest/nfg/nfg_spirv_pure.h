// N0 ceiling bit 1024: may a depth-only (colourless) fragment module be dropped from a pipeline without changing what
// the draw writes? Yes when the module has no fragment kill (OpKill / OpTerminateInvocation /
// OpDemoteToHelperInvocation), writes no depth / sample mask / stencil reference built-in (OpDecorate or
// OpMemberDecorate), and has no side effects: no image writes, no atomics of any kind (core 227..242, flag 318/319, the
// EXT float ones 5614/5615/6035), no storage-buffer / block-decorated buffer / storage-image variables, and no store
// through a PhysicalStorageBuffer pointer (BDA: such pointers come from OpConvertUToPtr / access chains, never from an
// OpVariable).
// Conservative: anything unknown says no.
//
// Pure header: std only (host test quest/nfg/tests/nfg_phase_test.cpp). Included at global scope (tests) and inside
// namespace rex::graphics::gta4_native (graphics_system.cpp via quest/nfg/nfg_cvars.inc).
#pragma once

#include <cstddef>
#include <cstdint>
#include <unordered_set>

namespace quest_nfg {

inline bool SpirvFsDepthPure(const uint32_t* words, size_t count) {
  if (!words || count < 5 || words[0] != 0x07230203u) return false;
  constexpr uint32_t kOpDecorate = 71, kOpMemberDecorate = 72, kOpVariable = 59, kOpTypePointer = 32,
                     kOpTypeForwardPointer = 39, kOpStore = 62, kOpCopyMemory = 63, kOpCopyMemorySized = 64,
                     kOpKill = 252, kOpTerminateInvocation = 4416, kOpDemote = 5380, kOpImageWrite = 99,
                     kOpAtomicFirst = 227, kOpAtomicLast = 242, kOpAtomicFlagTestAndSet = 318,
                     kOpAtomicFlagClear = 319, kOpAtomicFMinEXT = 5614, kOpAtomicFMaxEXT = 5615,
                     kOpAtomicFAddEXT = 6035;
  constexpr uint32_t kDecBlock = 2, kDecBufferBlock = 3, kDecBuiltIn = 11;
  constexpr uint32_t kBuiltInSampleMask = 20, kBuiltInFragDepth = 22, kBuiltInFragStencilRef = 5014;
  constexpr uint32_t kScStorageBuffer = 12, kScImage = 11, kScPhysicalStorageBuffer = 5349;
  const auto written_builtin = [&](uint32_t b) {
    return b == kBuiltInFragDepth || b == kBuiltInSampleMask || b == kBuiltInFragStencilRef;
  };
  // Pass 1: the decorations, the opcodes that are never pure, the PhysicalStorageBuffer pointer types.
  std::unordered_set<uint32_t> psb_types;
  size_t i = 5;
  while (i < count) {
    const uint32_t op = words[i] & 0xFFFFu, n = words[i] >> 16;
    if (!n || i + n > count) return false;  // malformed
    switch (op) {
      case kOpKill:
      case kOpTerminateInvocation:
      case kOpDemote:
      case kOpImageWrite:
      case kOpAtomicFlagTestAndSet:
      case kOpAtomicFlagClear:
      case kOpAtomicFMinEXT:
      case kOpAtomicFMaxEXT:
      case kOpAtomicFAddEXT:
        return false;
      case kOpDecorate:  // OpDecorate <target> <decoration> [literal]
        if (n >= 3 && words[i + 2] == kDecBufferBlock) return false;
        if (n >= 4 && words[i + 2] == kDecBuiltIn && written_builtin(words[i + 3])) return false;
        (void)kDecBlock;
        break;
      case kOpMemberDecorate:  // OpMemberDecorate <struct> <member> <decoration> [literal]
        if (n >= 4 && words[i + 3] == kDecBufferBlock) return false;
        if (n >= 5 && words[i + 3] == kDecBuiltIn && written_builtin(words[i + 4])) return false;
        break;
      case kOpVariable:
        if (n >= 4 && (words[i + 3] == kScStorageBuffer || words[i + 3] == kScImage ||
                       words[i + 3] == kScPhysicalStorageBuffer))
          return false;
        break;
      case kOpTypePointer:  // OpTypePointer <result> <storage class> <type>
        if (n >= 3 && words[i + 2] == kScPhysicalStorageBuffer) psb_types.insert(words[i + 1]);
        break;
      case kOpTypeForwardPointer:  // OpTypeForwardPointer <pointer type> <storage class>
        if (n >= 3 && words[i + 2] == kScPhysicalStorageBuffer) psb_types.insert(words[i + 1]);
        break;
      default:
        if (op >= kOpAtomicFirst && op <= kOpAtomicLast) return false;
        break;
    }
    i += n;
  }
  if (psb_types.empty()) return true;
  // Pass 2: the ids typed as a PhysicalStorageBuffer pointer (any instruction with <result type> <result id>: a
  // conversion, an access chain, a load of a pointer, a phi ...), then a store / memory copy through one of them.
  // (Over-inclusive on purpose: an opcode whose word 1 is not a result type may add an unrelated id; that only makes
  // the test say "not pure" more often.)
  std::unordered_set<uint32_t> psb_ids;
  i = 5;
  while (i < count) {
    const uint32_t op = words[i] & 0xFFFFu, n = words[i] >> 16;
    if (op != kOpTypePointer && op != kOpTypeForwardPointer && n >= 3 && psb_types.count(words[i + 1]))
      psb_ids.insert(words[i + 2]);
    i += n;
  }
  i = 5;
  while (i < count) {
    const uint32_t op = words[i] & 0xFFFFu, n = words[i] >> 16;
    if ((op == kOpStore || op == kOpCopyMemory || op == kOpCopyMemorySized) && n >= 2 && psb_ids.count(words[i + 1]))
      return false;  // (OpStore <pointer> <object>; OpCopyMemory <target> <source>)
    i += n;
  }
  return true;
}

// What a fragment module declares and writes, for the EFT null-FS rule. eft: OpExecutionMode EarlyFragmentTests;
// depth_write: BuiltIn FragDepth or FragStencilRef decorated (OpDecorate / OpMemberDecorate: an Output written by the
// module); sample_mask: BuiltIn SampleMask decorated; kill: OpKill / OpTerminateInvocation /
// OpDemoteToHelperInvocation anywhere (dead code under a spec constant included); side: image writes, atomics (core,
// flag, EXT float), StorageBuffer / Image / PSB variables, BufferBlock, a store or memory copy through a
// PhysicalStorageBuffer pointer. valid: the stream parsed.
struct SpirvFsInfo {
  bool valid = false, eft = false, depth_write = false, sample_mask = false, kill = false, side = false;
  // 4-bit summary (graphics_system.h NativeShader::n3_fs_scan, 4 bits per module index): bit 0 eft, 1 depth_write,
  // 2 side, 3 kill. 0xF when the stream did not parse (every flag set: never eligible).
  uint8_t Nibble() const {
    if (!valid) return 0xFu;
    return uint8_t((eft ? 1u : 0u) | (depth_write ? 2u : 0u) | (side ? 4u : 0u) | (kill ? 8u : 0u));
  }
};
inline SpirvFsInfo SpirvFsScan(const uint32_t* words, size_t count) {
  SpirvFsInfo o;
  if (!words || count < 5 || words[0] != 0x07230203u) return o;
  constexpr uint32_t kOpExecutionMode = 16, kOpDecorate = 71, kOpMemberDecorate = 72, kOpVariable = 59,
                     kOpTypePointer = 32, kOpTypeForwardPointer = 39, kOpStore = 62, kOpCopyMemory = 63,
                     kOpCopyMemorySized = 64, kOpKill = 252, kOpTerminateInvocation = 4416, kOpDemote = 5380,
                     kOpImageWrite = 99, kOpAtomicFirst = 227, kOpAtomicLast = 242, kOpAtomicFlagTestAndSet = 318,
                     kOpAtomicFlagClear = 319, kOpAtomicFMinEXT = 5614, kOpAtomicFMaxEXT = 5615,
                     kOpAtomicFAddEXT = 6035;
  constexpr uint32_t kModeEarlyFragmentTests = 9, kDecBufferBlock = 3, kDecBuiltIn = 11;
  constexpr uint32_t kBuiltInSampleMask = 20, kBuiltInFragDepth = 22, kBuiltInFragStencilRef = 5014;
  constexpr uint32_t kScStorageBuffer = 12, kScImage = 11, kScPhysicalStorageBuffer = 5349;
  std::unordered_set<uint32_t> psb_types;
  const auto builtin = [&](uint32_t b) {
    if (b == kBuiltInFragDepth || b == kBuiltInFragStencilRef) o.depth_write = true;
    if (b == kBuiltInSampleMask) o.sample_mask = true;
  };
  size_t i = 5;
  while (i < count) {
    const uint32_t op = words[i] & 0xFFFFu, n = words[i] >> 16;
    if (!n || i + n > count) return SpirvFsInfo{};  // malformed: valid = false
    switch (op) {
      case kOpExecutionMode:  // OpExecutionMode <entry> <mode> [literals]
        if (n >= 3 && words[i + 2] == kModeEarlyFragmentTests) o.eft = true;
        break;
      case kOpKill:
      case kOpTerminateInvocation:
      case kOpDemote:
        o.kill = true;
        break;
      case kOpImageWrite:
      case kOpAtomicFlagTestAndSet:
      case kOpAtomicFlagClear:
      case kOpAtomicFMinEXT:
      case kOpAtomicFMaxEXT:
      case kOpAtomicFAddEXT:
        o.side = true;
        break;
      case kOpDecorate:
        if (n >= 3 && words[i + 2] == kDecBufferBlock) o.side = true;
        if (n >= 4 && words[i + 2] == kDecBuiltIn) builtin(words[i + 3]);
        break;
      case kOpMemberDecorate:
        if (n >= 4 && words[i + 3] == kDecBufferBlock) o.side = true;
        if (n >= 5 && words[i + 3] == kDecBuiltIn) builtin(words[i + 4]);
        break;
      case kOpVariable:
        if (n >= 4 && (words[i + 3] == kScStorageBuffer || words[i + 3] == kScImage ||
                       words[i + 3] == kScPhysicalStorageBuffer))
          o.side = true;
        break;
      case kOpTypePointer:
        if (n >= 3 && words[i + 2] == kScPhysicalStorageBuffer) psb_types.insert(words[i + 1]);
        break;
      case kOpTypeForwardPointer:
        if (n >= 3 && words[i + 2] == kScPhysicalStorageBuffer) psb_types.insert(words[i + 1]);
        break;
      default:
        if (op >= kOpAtomicFirst && op <= kOpAtomicLast) o.side = true;
        break;
    }
    i += n;
  }
  if (!psb_types.empty()) {
    std::unordered_set<uint32_t> psb_ids;
    for (i = 5; i < count;) {
      const uint32_t op = words[i] & 0xFFFFu, n = words[i] >> 16;
      if (op != kOpTypePointer && op != kOpTypeForwardPointer && n >= 3 && psb_types.count(words[i + 1]))
        psb_ids.insert(words[i + 2]);
      i += n;
    }
    for (i = 5; i < count;) {
      const uint32_t op = words[i] & 0xFFFFu, n = words[i] >> 16;
      if ((op == kOpStore || op == kOpCopyMemory || op == kOpCopyMemorySized) && n >= 2 && psb_ids.count(words[i + 1]))
        o.side = true;
      i += n;
    }
  }
  o.valid = true;
  return o;
}
// B1's rule: with EarlyFragmentTests the depth / stencil tests, their writes and sample counting happen before the
// fragment shader; discard and SampleMask then affect only colour, and a colourless atlas pass has none. So the module
// may be dropped iff it declares EFT, writes no FragDepth / FragStencilRef and has no side effect. OpKill / Demote /
// SampleMask are allowed (unlike SpirvFsDepthPure).
inline bool SpirvFsEftDepthOnly(const uint32_t* words, size_t count) {
  const SpirvFsInfo s = SpirvFsScan(words, count);
  return s.valid && s.eft && !s.depth_write && !s.side;
}

}  // namespace quest_nfg
