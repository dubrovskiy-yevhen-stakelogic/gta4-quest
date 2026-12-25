// renderer glue in quest/deferred/nd_cull_probe.inc: the gl_Position slice of a FINAL
// vertex-shader module (what vkCreateShaderModule gets: legacy-mul, descriptor remap,
// watchdog, UBO constants, stereo eye patch, C1a) evaluated for one draw as an affine map of
// the position attribute, with a forward bound on the GPU's fp32 rounding.
//
//   clip_j(p) = c_j. (p0, p1, p2, p3, 1)                      (exact real arithmetic)
//   |clip_j(p)| <= m_j. (|p0|, |p1|, |p2|, |p3|, 1)
//   |gpu_clip_j(p) - clip_j(p)| <= e_j. (|p0|, |p1|, |p2|, |p3|, 1)
//
// p = the vec4 the shader reads from the vertex input at Location 0 (POSITION /
// POSITIONT: ConvertVertexUsageToLocation). Everything else the slice reads must be a
// value the draw fixes: constant-bank words (set 2 binding 0 / 1 / 2 or the bank
// addresses pushed at 0 / 8 / 16), the stereo eye block (push 64..176), literals.
//
// HOW. Build (once per module): parse, find main and the variable holding BuiltIn
// Position, and take the backward slice of every store into it: data operands, the
// stores into every Function / Private / Output variable a slice load reads, and every
// conditional branch / switch selector of main (so the control path is known). Evaluate
// (per draw, twice: one eye block per eye): run main's control flow concretely and only
// the slice instructions, on leaves that are
//   * integers / booleans (exact; 32 or 64 bit), bank addresses (bank, byte offset),
//   * floats as affine forms (c, m, e) above, or
//   * unknown.
// Branch conditions must come out known (constant banks decide them; else: refused).
// Affine arithmetic: FAdd / FSub / FNegate, FMul / FDiv / Dot / *TimesScalar / *Times*
// when one factor is a constant; NMax / NMin / FMax / FMin of an id with itself is the
// identity (XenosRecomp's `NMax(x, x)` saturation guard); other operations only on
// constants (else unknown). gl_Position must end as four affine floats.
//
// ERROR MODEL (why e bounds the GPU): every fp32 add / mul rounds with relative error at
// most u = 2^-24 (round to nearest); we charge 4u = 2^-22 per operation on the bound of
// the operands' magnitudes (|a| + |b| + their errors), which also covers an FMA
// contraction (one rounding fewer) and a driver that reassociates a sum of products (each
// reordered partial sum is bounded by the same sum of magnitudes, charged once per
// addition). Division / sqrt / inversesqrt (constants only, in practice): 2^-20 relative.
// Plus 2^-120 absolute per operation (flush-to-zero of denormals). The forms are exact
// in double up to ~2^-50 relative, which the consumer's slack covers
// (nd_tri_cull.h). Operations a RelaxedPrecision decoration lets the driver run in
// fp16 are refused (kRelaxed), as are 16-bit float types and spec constants in the slice.
//
// Not in scope: modules with function calls in main (kCall), stores / slice loads through
// pointers whose variable is unknown (kStorePtr / kLoadPtr), OpCopyMemory. Header only,
// no Vulkan; host test quest/deferred/tests/nd_cull_tests.cpp runs it on dumped modules.
//
// TAPE: Evaluate takes an optional NdSliceTapeSink (quest/deferred/nd_slice_tape.h records
// the evaluation as a linear tape the GPU replays on another draw's banks). Null (the
// default): no hook does anything and every result is bit for bit what it was before. Each
// float leaf carries a tape reference (0: the value does not depend on the draw's bank / eye
// / position bytes, i.e. a literal).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

namespace quest_nd {

struct NdAff {
  double c[5];  // value = c . (p0, p1, p2, p3, 1)
  double m[5];  // |value| <= m . (|p|, 1)
  double e[5];  // |gpu value - value| <= e . (|p|, 1)
};

// What one draw fixes. Banks: the bytes the GPU reads for VS bank (0), PS bank (1) and
// shared bank (2), host byte order; reads past bank_size are unknown. eye_block: the 28
// floats of push constants 64..176 (stereo eye block), or null (unknown).
struct NdSliceBanks {
  const uint8_t* bank[3] = {nullptr, nullptr, nullptr};
  uint32_t bank_size[3] = {0, 0, 0};
  const float* eye_block = nullptr;
};

// D3 tape hooks (nd_slice_tape.h implements them). `tape` of an argument: 0 = literal (draw
// independent), else the recorder's reference. Called only while a sink is passed to
// Evaluate (thread local: the static leaf helpers reach it without a pointer).
struct NdSliceTapeArg {
  const NdAff* f;
  uint32_t tape;
};
class NdSliceTapeSink {
 public:
  enum Op : uint8_t {
    kAdd = 0, kSub, kMul, kDiv, kNeg, kSqrt, kRsqrt, kFloor, kAbs, kMin, kMax, kClamp, kOpCount
  };
  virtual ~NdSliceTapeSink() = default;
  // Float leaves: a bank word (bank 0..2, byte offset), an eye-block float, a position component.
  virtual uint32_t BankFloat(uint8_t bank, int64_t byte_offset) = 0;
  virtual uint32_t EyeFloat(uint32_t index) = 0;
  virtual uint32_t Position(uint32_t component) = 0;
  // A float result of `op` on args (at least one taped); returns the result's reference.
  virtual uint32_t Float(uint8_t op, uint32_t n, const NdSliceTapeArg* args, const NdAff& result) = 0;
  // Integers / booleans the draw's bytes decide: the value this evaluation saw.
  //   bank 0..2 or 3 (eye block, byte offset 64..176); as_bool: the word's != 0 test.
  virtual void GuardWord(uint8_t bank, int64_t byte_offset, uint32_t value, bool as_bool) = 0;
  virtual void GuardFToI(NdSliceTapeArg x, bool is_signed, uint32_t width, uint64_t value) = 0;
  virtual void GuardFCmp(uint32_t spv_op, NdSliceTapeArg x, NdSliceTapeArg y, bool result) = 0;
  virtual void GuardBits(NdSliceTapeArg x, uint32_t bits) = 0;
  // gl_Position component j at the end of a successful evaluation.
  virtual void Output(uint32_t component, NdSliceTapeArg x) = 0;
};
inline NdSliceTapeSink*& NdSliceTapeTls() {
  static thread_local NdSliceTapeSink* sink = nullptr;
  return sink;
}

class NdVsSlice {
 public:
  enum Refuse : uint8_t {
    kOk = 0, kParse, kNoMain, kNoPosition, kCall, kStorePtr, kLoadPtr, kCopyMemory, kRelaxed,
    kSpec, kHalf, kTooBig,                                      // Build
    kBranch, kSteps, kOpaque, kPhi, kNoInput,                   // Evaluate
    kRefuseCount
  };
  static const char* RefuseName(uint8_t r) {
    static const char* const kNames[] = {"ok", "parse", "no_main", "no_position", "call",
                                         "store_ptr", "load_ptr", "copy_memory", "relaxed",
                                         "spec", "half", "too_big", "branch", "steps", "opaque",
                                         "phi", "no_input"};
    return r < kRefuseCount ? kNames[r] : "?";
  }

  // Once per module. False: refuse() says why (the module is never culled).
  bool Build(const uint32_t* words, size_t count);
  uint8_t refuse() const { return refuse_; }
  uint32_t slice_size() const { return slice_count_; }
  uint32_t main_size() const { return uint32_t(main_.size()); }
  bool reads_position() const { return position_input_ != 0; }

  // Per draw and eye. False: why = Refuse (kBranch / kSteps / kOpaque / kPhi / kNoInput).
  // sink: records the evaluation as a tape (nd_slice_tape.h); null: no recording.
  bool Evaluate(const NdSliceBanks& banks, NdAff out[4], uint8_t* why,
                NdSliceTapeSink* sink = nullptr);
  // Diagnostics (host test): opcodes of the first slice instructions whose result has an
  // unknown leaf after the last Evaluate, in program order ("op@index").
  std::string DebugUnknown(uint32_t limit = 6) {
    std::string text;
    // The chain from the store into Position down to the first unknown whose operands are known.
    for (uint32_t idx = uint32_t(main_.size()); idx-- > 0;) {
      if (!in_slice_[idx] || main_[idx].op != 62) continue;
      bool psb = false;
      if (RootVar(w_[main_[idx].off + 1], &psb) != int32_t(position_var_ - 1)) continue;
      uint32_t id = w_[main_[idx].off + 2];
      text += "chain:";
      for (int depth = 0; depth < 40; ++depth) {
        if (id >= bound_ || def_main_[id] < 0) break;
        const uint32_t d = uint32_t(def_main_[id]);
        const Inst& in = main_[d];
        const uint32_t extra = in.op == 12 && in.wc > 4 ? w_[in.off + 4] : 0;
        text += " " + std::to_string(in.op) + (extra ? ":" + std::to_string(extra) : "");
        uint32_t next = 0;
        const uint32_t first = in.op == 12 ? 5 : 3;
        for (uint32_t k = first; k < in.wc && !next; ++k) {
          const uint32_t o = w_[in.off + k];
          const Leaf* v = o < bound_ ? Val(o) : nullptr;
          if (!v || def_main_[o] < 0) continue;
          for (uint32_t j = 0; j < TypeLeaves(type_of_[o]); ++j)
            if (v[j].kind == kUnknown) next = o;
        }
        if (in.op == 61) {  // through memory: the last store into that spot
          text += "(load)";
          break;
        }
        if (!next) break;
        id = next;
      }
      text += " | ";
      if (text.size() > 400) break;
    }
    for (uint32_t idx = 0; idx < main_.size() && limit; ++idx) {
      if (!in_slice_[idx] || main_[idx].wc < 3 || main_[idx].op == 62) continue;
      const uint32_t id = w_[main_[idx].off + 2];
      const Leaf* v = id < bound_ ? Val(id) : nullptr;
      if (!v || def_main_[id] != int32_t(idx)) continue;
      bool unknown = false;
      for (uint32_t k = 0; k < TypeLeaves(type_of_[id]); ++k) unknown |= v[k].kind == kUnknown;
      if (!unknown) continue;
      uint32_t extra = main_[idx].op == 12 && main_[idx].wc > 4 ? w_[main_[idx].off + 4] : 0;
      text += std::to_string(main_[idx].op) + (extra ? ":" + std::to_string(extra) : "") + "@" +
              std::to_string(idx) + " ";
      --limit;
    }
    return text;
  }

 private:
  // ---- leaves ----
  enum : uint8_t { kUnknown = 0, kFloat = 1, kInt = 2, kAddr = 3 };
  struct Leaf {
    uint8_t kind = kUnknown;
    uint8_t width = 32;  // kInt: 1 (bool), 32, 64
    uint8_t bank = 0;    // kAddr
    uint64_t i = 0;      // kInt value (masked to width), kAddr byte offset
    NdAff f;             // kFloat
    uint32_t tape = 0;   // kFloat: D3 tape reference (0: literal; only with a sink)
  };
  // The tape reference of a float result of `op` (r unchanged without a sink, when r is not
  // a known float, or when every argument is a literal).
  static Leaf Taped(uint8_t op, Leaf r, const Leaf& a, const Leaf* b = nullptr,
                    const Leaf* c = nullptr) {
    NdSliceTapeSink* sink = NdSliceTapeTls();
    if (!sink || r.kind != kFloat) return r;
    const uint32_t any = a.tape | (b ? b->tape : 0u) | (c ? c->tape : 0u);
    if (!any) {
      r.tape = 0;
      return r;
    }
    const NdSliceTapeArg args[3] = {{&a.f, a.tape}, {b ? &b->f : nullptr, b ? b->tape : 0u},
                                    {c ? &c->f : nullptr, c ? c->tape : 0u}};
    r.tape = sink->Float(op, c ? 3u : b ? 2u : 1u, args, r.f);
    return r;
  }
  static NdSliceTapeArg TapeArg(const Leaf& l) { return {&l.f, l.tape}; }
  struct Type {
    uint8_t k = 0;  // 1 void 2 bool 3 int 4 float 5 vector 6 matrix 7 array 8 struct 9 pointer 10 rtarray 11 other
    uint32_t width = 0, sign = 0, elem = 0, count = 0, storage = 0;
    uint32_t leaves = 0;
    std::vector<uint32_t> members;
  };
  enum : uint8_t { kPtrUnknown = 0, kPtrMem, kPtrBank, kPtrPush, kPtrInput, kPtrInputOther };
  struct Ptr {
    uint8_t kind = kPtrUnknown;
    uint8_t bank = 0;
    uint8_t row_major = 0;
    uint32_t type = 0;     // pointee type
    uint32_t mstride = 0;  // matrix stride of a pointee matrix (bank / push)
    int32_t var = -1;      // memory variable index (also on an unknown pointer into it)
    int64_t off = 0;       // kPtrMem / kPtrInput: leaf offset; kPtrBank / kPtrPush: bytes
  };
  struct Inst {
    uint16_t op = 0, wc = 0;
    uint32_t off = 0;  // word offset
  };
  struct Var {
    uint32_t id = 0, type = 0, storage = 0, init = 0;
    uint32_t leaf_off = 0, leaves = 0;
    uint8_t role = 0;  // 0 memory, 1 bank, 2 push, 3 position input, 4 other input, 5 unknown
    uint8_t bank = 0;
  };

  const uint32_t* w_ = nullptr;
  size_t n_ = 0;
  uint32_t bound_ = 0;
  uint8_t refuse_ = kParse;
  uint32_t glsl_set_ = 0;
  uint32_t position_var_ = 0;        // index + 1 into vars_ of the variable holding Position
  uint32_t position_leaf_ = 0;       // leaf offset of Position in it
  uint32_t position_input_ = 0;      // index + 1 into vars_ of the Location-0 input
  uint32_t slice_count_ = 0;
  std::vector<uint32_t> words_;
  std::vector<Type> types_;
  std::vector<uint32_t> type_of_;    // result type of an id (values, constants, variables)
  std::vector<int32_t> def_main_;    // id -> index into main_ (or -1)
  std::vector<uint8_t> is_const_;    // id is a (non-spec) constant / undef with a value slot
  std::vector<uint8_t> is_spec_;
  std::vector<uint8_t> relaxed_;
  std::vector<int32_t> var_of_;      // id -> index into vars_ (or -1)
  std::vector<uint32_t> slot_;       // id -> leaf offset in vals_ (UINT32_MAX: none)
  std::vector<uint32_t> array_stride_, builtin_, location_, binding_, set_;
  std::unordered_map<uint64_t, uint32_t> member_offset_, member_mstride_, member_builtin_;
  std::unordered_map<uint64_t, uint8_t> member_row_major_;
  std::vector<Inst> main_;
  std::vector<uint8_t> in_slice_;
  std::unordered_map<uint32_t, uint32_t> label_at_;  // label id -> index into main_
  std::vector<Var> vars_;
  std::vector<Leaf> vals_, mem_, mem_init_;
  std::vector<Ptr> ptrs_;
  uint32_t mem_leaves_ = 0;
  std::vector<Leaf> scratch_;

  static constexpr double kU = 1.0 / 4194304.0;       // 2^-22 per add / mul
  static constexpr double kUDiv = 1.0 / 1048576.0;    // 2^-20 div / sqrt / rsqrt
  static constexpr double kTiny = 7.52316384526264e-37;  // 2^-120
  static constexpr uint32_t kMaxLeaves = 64;
  static constexpr uint32_t kMaxSteps = 400000;

  static uint64_t Key(uint32_t a, uint32_t b) { return uint64_t(a) << 32 | b; }
  static uint64_t Mask(uint64_t v, uint32_t width) {
    return width >= 64 ? v : width == 1 ? (v & 1u) : (v & ((uint64_t(1) << width) - 1));
  }
  static int64_t Signed(uint64_t v, uint32_t width) {
    if (width >= 64) return int64_t(v);
    if (width == 1) return int64_t(v & 1u);
    const uint64_t sign = uint64_t(1) << (width - 1);
    v = Mask(v, width);
    return int64_t((v ^ sign) - sign);
  }
  static Leaf Unknown() { return Leaf{}; }
  static Leaf IntLeaf(uint64_t v, uint32_t width) {
    Leaf l;
    l.kind = kInt;
    l.width = uint8_t(width);
    l.i = Mask(v, width);
    return l;
  }
  static Leaf FloatConst(double v) {
    Leaf l;
    if (!std::isfinite(v)) return l;
    l.kind = kFloat;
    for (int k = 0; k < 5; ++k) l.f.c[k] = l.f.m[k] = l.f.e[k] = 0.0;
    l.f.c[4] = v;
    l.f.m[4] = std::fabs(v);
    return l;
  }
  static bool IsConstF(const Leaf& l) {
    if (l.kind != kFloat) return false;
    for (int k = 0; k < 4; ++k)
      if (l.f.c[k] != 0.0 || l.f.m[k] != 0.0 || l.f.e[k] != 0.0) return false;
    return true;
  }
  static Leaf Add(const Leaf& a, const Leaf& b, double sign) {
    if (a.kind != kFloat || b.kind != kFloat) return Unknown();
    Leaf r;
    r.kind = kFloat;
    for (int k = 0; k < 5; ++k) {
      r.f.c[k] = a.f.c[k] + sign * b.f.c[k];
      r.f.m[k] = a.f.m[k] + b.f.m[k];
      r.f.e[k] = a.f.e[k] + b.f.e[k] + kU * (a.f.m[k] + b.f.m[k] + a.f.e[k] + b.f.e[k]);
    }
    r.f.e[4] += kTiny;
    if (IsConstF(r)) r.f.m[4] = std::fabs(r.f.c[4]);
    return Taped(sign > 0 ? NdSliceTapeSink::kAdd : NdSliceTapeSink::kSub, Finite(r), a, &b);
  }
  static Leaf Finite(const Leaf& r) {
    if (r.kind != kFloat) return r;
    for (int k = 0; k < 5; ++k)
      if (!std::isfinite(r.f.c[k]) || !std::isfinite(r.f.m[k]) || !std::isfinite(r.f.e[k]) ||
          r.f.m[k] > 1e30 || r.f.e[k] > 1e30)
        return Unknown();
    return r;
  }
  // a * b with one constant factor (affine * constant); else unknown.
  static Leaf Mul(const Leaf& a, const Leaf& b) {
    if (a.kind != kFloat || b.kind != kFloat) return Unknown();
    const bool ca = IsConstF(a), cb = IsConstF(b);
    if (!ca && !cb) return Unknown();
    const Leaf& k = ca ? a : b;
    const Leaf& x = ca ? b : a;
    const double kv = k.f.c[4], ke = k.f.e[4], ka = std::fabs(kv);
    Leaf r;
    r.kind = kFloat;
    for (int i = 0; i < 5; ++i) {
      r.f.c[i] = kv * x.f.c[i];
      r.f.m[i] = ka * x.f.m[i];
      r.f.e[i] = ka * x.f.e[i] + ke * (x.f.m[i] + x.f.e[i]) +
                 kU * (ka + ke) * (x.f.m[i] + x.f.e[i]);
    }
    r.f.e[4] += kTiny;
    if (IsConstF(r)) r.f.m[4] = std::fabs(r.f.c[4]);
    return Taped(NdSliceTapeSink::kMul, Finite(r), a, &b);
  }
  // a / b, b constant away from 0.
  static Leaf Div(const Leaf& a, const Leaf& b) {
    if (a.kind != kFloat || !IsConstF(b)) return Unknown();
    const double kv = b.f.c[4], ke = b.f.e[4], ka = std::fabs(kv);
    if (!(ka > 2.0 * ke) || ka == 0.0) return Unknown();
    const double low = ka - ke;
    Leaf r;
    r.kind = kFloat;
    for (int i = 0; i < 5; ++i) {
      const double mag = a.f.m[i] + a.f.e[i];
      r.f.c[i] = a.f.c[i] / kv;
      r.f.m[i] = a.f.m[i] / ka;
      r.f.e[i] = a.f.e[i] / low + mag * ke / (ka * low) + kUDiv * mag / low;
    }
    r.f.e[4] += kTiny;
    if (IsConstF(r)) r.f.m[4] = std::fabs(r.f.c[4]);
    return Taped(NdSliceTapeSink::kDiv, Finite(r), a, &b);
  }
  // A unary function f on a constant with |f'| <= slope over [v - e, v + e].
  static Leaf ConstUnary(double /*v*/, double fv, double slope, double e, double rel) {
    Leaf r = FloatConst(fv);
    if (r.kind != kFloat) return r;
    r.f.e[4] = slope * e + rel * std::fabs(fv) + kTiny;
    r.f.m[4] = std::fabs(fv);
    return Finite(r);
  }

  uint32_t Word(uint32_t inst, uint32_t k) const { return w_[main_[inst].off + k]; }
  uint32_t TypeLeaves(uint32_t type) const { return type < types_.size() ? types_[type].leaves : 0; }
  bool LeafPath(uint32_t type, uint32_t index, uint32_t& off, uint32_t& sub) const;
  void ReadBank(uint32_t type, const uint8_t* bytes, uint32_t size, int64_t off, uint32_t mstride,
                bool row_major, uint8_t bank_tag, const float* eye, std::vector<Leaf>& out) const;
  int32_t RootVar(uint32_t id, bool* psb) const;
  bool Exec(uint32_t inst, const NdSliceBanks& banks, uint8_t* why);
  Leaf* Val(uint32_t id) { return id < slot_.size() && slot_[id] != UINT32_MAX ? &vals_[slot_[id]] : nullptr; }
};

// ============================================================================
inline bool NdVsSlice::LeafPath(uint32_t type, uint32_t index, uint32_t& off, uint32_t& sub) const {
  if (type >= types_.size()) return false;
  const Type& t = types_[type];
  switch (t.k) {
    case 5:
      if (index >= t.count) return false;
      off += index;
      sub = t.elem;
      return true;
    case 6: {
      if (index >= t.count) return false;
      const uint32_t col = TypeLeaves(t.elem);
      off += index * col;
      sub = t.elem;
      return true;
    }
    case 7:
      if (index >= t.count) return false;
      off += index * TypeLeaves(t.elem);
      sub = t.elem;
      return true;
    case 8:
      if (index >= t.members.size()) return false;
      for (uint32_t m = 0; m < index; ++m) off += TypeLeaves(t.members[m]);
      sub = t.members[index];
      return true;
    default:
      return false;
  }
}

// Leaves of `type` read at byte `off` of a bank (or push block when bank_tag == 0xFF).
inline void NdVsSlice::ReadBank(uint32_t type, const uint8_t* bytes, uint32_t size, int64_t off,
                                uint32_t mstride, bool row_major, uint8_t bank_tag,
                                const float* eye, std::vector<Leaf>& out) const {
  if (type >= types_.size()) return;
  const Type& t = types_[type];
  const bool push = bank_tag == 0xFF;
  const auto read32 = [&](int64_t o, uint32_t& v) {
    if (push) {
      if (!eye || o < 64 || o + 4 > 176 || (o & 3)) return false;
      std::memcpy(&v, &eye[(o - 64) / 4], 4);
      return true;
    }
    if (!bytes || o < 0 || o + 4 > int64_t(size)) return false;
    std::memcpy(&v, bytes + o, 4);
    return true;
  };
  NdSliceTapeSink* const sink = NdSliceTapeTls();  // Guards / leaves (null: none)
  const uint8_t tape_bank = push ? 3 : bank_tag;
  switch (t.k) {
    case 2: {  // bool in a block: 32-bit word
      uint32_t v = 0;
      const bool known = read32(off, v);
      if (known && sink) sink->GuardWord(tape_bank, off, v != 0, true);
      out.push_back(known ? IntLeaf(v != 0, 1) : Unknown());
      return;
    }
    case 3: {
      if (t.width == 64) {
        if (push && (off == 0 || off == 8 || off == 16)) {  // NativePushConstants bank addresses
          Leaf l;
          l.kind = kAddr;
          l.bank = uint8_t(off / 8);
          l.i = 0;
          out.push_back(l);
          return;
        }
        uint32_t lo, hi;
        if (!push && read32(off, lo) && read32(off + 4, hi)) {
          if (sink) {
            sink->GuardWord(tape_bank, off, lo, false);
            sink->GuardWord(tape_bank, off + 4, hi, false);
          }
          out.push_back(IntLeaf(uint64_t(hi) << 32 | lo, 64));
        } else {
          out.push_back(Unknown());
        }
        return;
      }
      uint32_t v = 0;
      const bool known = t.width == 32 && read32(off, v);
      if (known && sink) sink->GuardWord(tape_bank, off, v, false);
      out.push_back(known ? IntLeaf(v, 32) : Unknown());
      return;
    }
    case 4: {
      uint32_t v;
      if (t.width != 32 || !read32(off, v)) {
        out.push_back(Unknown());
        return;
      }
      float f;
      std::memcpy(&f, &v, 4);
      Leaf l = FloatConst(double(f));
      if (sink && l.kind == kFloat)
        l.tape = push ? sink->EyeFloat(uint32_t((off - 64) / 4)) : sink->BankFloat(bank_tag, off);
      out.push_back(l);
      return;
    }
    case 5: {
      const uint32_t step = types_[t.elem].width == 64 ? 8 : 4;
      for (uint32_t i = 0; i < t.count; ++i)
        ReadBank(t.elem, bytes, size, off + int64_t(i) * step, 0, false, bank_tag, eye, out);
      return;
    }
    case 6: {
      const Type& col = types_[t.elem];
      for (uint32_t c = 0; c < t.count; ++c)
        for (uint32_t r = 0; r < col.count; ++r) {
          const int64_t o = row_major ? off + int64_t(r) * mstride + int64_t(c) * 4
                                      : off + int64_t(c) * mstride + int64_t(r) * 4;
          if (!mstride) {
            out.push_back(Unknown());
          } else {
            ReadBank(col.elem, bytes, size, o, 0, false, bank_tag, eye, out);
          }
        }
      return;
    }
    case 7: {
      const uint32_t stride = type < array_stride_.size() ? array_stride_[type] : 0;
      for (uint32_t i = 0; i < t.count; ++i) {
        if (!stride) {
          for (uint32_t k = 0; k < TypeLeaves(t.elem); ++k) out.push_back(Unknown());
        } else {
          ReadBank(t.elem, bytes, size, off + int64_t(i) * stride, mstride, row_major, bank_tag,
                   eye, out);
        }
      }
      return;
    }
    case 8:
      for (uint32_t m = 0; m < t.members.size(); ++m) {
        const auto o = member_offset_.find(Key(type, m));
        const auto s = member_mstride_.find(Key(type, m));
        const auto rm = member_row_major_.find(Key(type, m));
        if (o == member_offset_.end()) {
          for (uint32_t k = 0; k < TypeLeaves(t.members[m]); ++k) out.push_back(Unknown());
          continue;
        }
        ReadBank(t.members[m], bytes, size, off + o->second,
                 s != member_mstride_.end() ? s->second : 0,
                 rm != member_row_major_.end() && rm->second, bank_tag, eye, out);
      }
      return;
    default:
      for (uint32_t k = 0; k < t.leaves; ++k) out.push_back(Unknown());
      return;
  }
}

// The variable a pointer id is derived from (index into vars_), -1 when unknown;
// *psb: derived from ConvertUToPtr / Bitcast (a bank address: read-only memory).
inline int32_t NdVsSlice::RootVar(uint32_t id, bool* psb) const {
  for (int depth = 0; depth < 64 && id < bound_; ++depth) {
    if (var_of_[id] >= 0) return var_of_[id];
    const int32_t d = def_main_[id];
    if (d < 0) return -1;
    const Inst& in = main_[d];
    switch (in.op) {
      case 65: case 66: case 67: case 83:  // AccessChain, InBounds, PtrAccessChain, CopyObject
        id = w_[in.off + 3];
        continue;
      case 120: case 124:  // ConvertUToPtr, Bitcast
        if (psb) *psb = true;
        return -1;
      default:
        return -1;
    }
  }
  return -1;
}

inline bool NdVsSlice::Build(const uint32_t* words, size_t count) {
  refuse_ = kParse;
  if (!words || count < 5 || words[0] != 0x07230203u) return false;
  words_.assign(words, words + count);
  w_ = words_.data();
  n_ = count;
  bound_ = w_[3];
  if (bound_ == 0 || bound_ > (1u << 22)) return false;
  types_.assign(bound_, Type{});
  type_of_.assign(bound_, 0);
  def_main_.assign(bound_, -1);
  is_const_.assign(bound_, 0);
  is_spec_.assign(bound_, 0);
  relaxed_.assign(bound_, 0);
  var_of_.assign(bound_, -1);
  slot_.assign(bound_, UINT32_MAX);
  array_stride_.assign(bound_, 0);
  builtin_.assign(bound_, UINT32_MAX);
  location_.assign(bound_, UINT32_MAX);
  binding_.assign(bound_, UINT32_MAX);
  set_.assign(bound_, UINT32_MAX);
  member_offset_.clear();
  member_mstride_.clear();
  member_builtin_.clear();
  member_row_major_.clear();
  main_.clear();
  label_at_.clear();
  vars_.clear();
  vals_.clear();
  ptrs_.assign(bound_, Ptr{});
  position_var_ = position_leaf_ = position_input_ = 0;
  uint32_t entry = 0;
  bool in_main = false, saw_half = false;
  std::vector<uint32_t> constants;  // ids with a value slot filled below (order of definition)
  for (size_t i = 5; i < n_;) {
    const uint32_t op = w_[i] & 0xFFFFu, wc = w_[i] >> 16;
    if (!wc || i + wc > n_) return false;
    const uint32_t* a = w_ + i;
    const auto id_ok = [&](uint32_t id) { return id < bound_; };
    switch (op) {
      case 11:  // OpExtInstImport
        if (wc >= 3 && std::strncmp(reinterpret_cast<const char*>(a + 2), "GLSL.std.450", 12) == 0)
          glsl_set_ = a[1];
        break;
      case 15:  // OpEntryPoint
        if (wc >= 3 && a[1] == 0 && !entry) entry = a[2];
        break;
      case 71:  // OpDecorate
        if (wc >= 3 && id_ok(a[1])) {
          const uint32_t target = a[1], deco = a[2];
          if (deco == 0) relaxed_[target] = 1;
          if (deco == 6 && wc >= 4) array_stride_[target] = a[3];
          if (deco == 11 && wc >= 4) builtin_[target] = a[3];
          if (deco == 30 && wc >= 4) location_[target] = a[3];
          if (deco == 33 && wc >= 4) binding_[target] = a[3];
          if (deco == 34 && wc >= 4) set_[target] = a[3];
          if (deco == 1) is_spec_[target] = 1;  // SpecId
        }
        break;
      case 72:  // OpMemberDecorate
        if (wc >= 4) {
          const uint64_t key = Key(a[1], a[2]);
          if (a[3] == 35 && wc >= 5) member_offset_[key] = a[4];
          if (a[3] == 7 && wc >= 5) member_mstride_[key] = a[4];
          if (a[3] == 4) member_row_major_[key] = 1;
          if (a[3] == 11 && wc >= 5) member_builtin_[key] = a[4];
        }
        break;
      case 19: if (id_ok(a[1])) types_[a[1]].k = 1; break;
      case 20: if (id_ok(a[1])) { types_[a[1]].k = 2; types_[a[1]].leaves = 1; } break;
      case 21:
        if (wc >= 4 && id_ok(a[1])) {
          types_[a[1]].k = 3; types_[a[1]].width = a[2]; types_[a[1]].sign = a[3];
          types_[a[1]].leaves = 1;
        }
        break;
      case 22:
        if (wc >= 3 && id_ok(a[1])) {
          types_[a[1]].k = 4; types_[a[1]].width = a[2]; types_[a[1]].leaves = 1;
          if (a[2] != 32) saw_half = true;
        }
        break;
      case 23: case 24:
        if (wc >= 4 && id_ok(a[1]) && id_ok(a[2])) {
          Type& t = types_[a[1]];
          t.k = op == 23 ? 5 : 6; t.elem = a[2]; t.count = a[3];
          t.leaves = a[3] * types_[a[2]].leaves;
        }
        break;
      case 28:  // OpTypeArray
        if (wc >= 4 && id_ok(a[1]) && id_ok(a[2]) && id_ok(a[3])) {
          Type& t = types_[a[1]];
          t.k = 7; t.elem = a[2];
          const uint32_t len = a[3];
          const Leaf* lv = slot_[len] != UINT32_MAX ? &vals_[slot_[len]] : nullptr;
          t.count = lv && lv->kind == kInt ? uint32_t(std::min<uint64_t>(lv->i, 1u << 20)) : 0;
          const uint64_t leaves = uint64_t(t.count) * types_[a[2]].leaves;
          t.leaves = uint32_t(std::min<uint64_t>(leaves, 1u << 24));
        }
        break;
      case 29: if (wc >= 3 && id_ok(a[1])) { types_[a[1]].k = 10; types_[a[1]].elem = a[2]; } break;
      case 30:
        if (id_ok(a[1])) {
          Type& t = types_[a[1]];
          t.k = 8;
          t.members.assign(a + 2, a + wc);
          uint64_t leaves = 0;
          for (uint32_t m : t.members) leaves += m < bound_ ? types_[m].leaves : 0;
          t.leaves = uint32_t(std::min<uint64_t>(leaves, 1u << 24));
        }
        break;
      case 32:
        if (wc >= 4 && id_ok(a[1])) {
          types_[a[1]].k = 9; types_[a[1]].storage = a[2]; types_[a[1]].elem = a[3];
        }
        break;
      case 39: break;  // OpTypeForwardPointer
      case 41: case 42: case 43: case 44: case 46: case 1:  // constants, null, undef
        if (wc >= 3 && id_ok(a[1]) && id_ok(a[2])) {
          const uint32_t type = a[1], id = a[2];
          type_of_[id] = type;
          const uint32_t leaves = TypeLeaves(type);
          if (leaves > kMaxLeaves * 64) break;
          slot_[id] = uint32_t(vals_.size());
          const Type& t = types_[type];
          if (op == 1) {
            vals_.resize(vals_.size() + leaves);
          } else if (op == 41 || op == 42) {
            vals_.push_back(IntLeaf(op == 41, 1));
          } else if (op == 43) {
            if (t.k == 4 && t.width == 32 && wc >= 4) {
              float f;
              std::memcpy(&f, &a[3], 4);
              vals_.push_back(FloatConst(double(f)));
            } else if (t.k == 3 && wc >= 4) {
              uint64_t v = a[3];
              if (t.width == 64 && wc >= 5) v |= uint64_t(a[4]) << 32;
              vals_.push_back(IntLeaf(v, t.width));
            } else {
              vals_.push_back(Unknown());
            }
          } else if (op == 46) {
            // Null: zeros of the right kind per leaf (floats 0.0, ints 0).
            for (uint32_t k = 0; k < leaves; ++k) vals_.push_back(IntLeaf(0, 32));
            size_t at = vals_.size() - leaves;
            const auto fill = [&](auto&& self, uint32_t ty) -> void {
              const Type& tt = types_[ty];
              if (tt.k == 4) { vals_[at++] = FloatConst(0.0); return; }
              if (tt.k == 2 || tt.k == 3) { vals_[at++] = IntLeaf(0, tt.k == 2 ? 1 : tt.width); return; }
              if (tt.k == 5 || tt.k == 6 || tt.k == 7) { for (uint32_t k = 0; k < tt.count; ++k) self(self, tt.elem); return; }
              if (tt.k == 8) { for (uint32_t mm : tt.members) self(self, mm); return; }
              at += tt.leaves;
            };
            fill(fill, type);
          } else {  // 44 composite
            for (uint32_t k = 3; k < wc; ++k) {
              const uint32_t part = a[k];
              const uint32_t pl = part < bound_ ? TypeLeaves(type_of_[part]) : 0;
              if (part < bound_ && slot_[part] != UINT32_MAX) {
                for (uint32_t j = 0; j < pl; ++j) vals_.push_back(vals_[slot_[part] + j]);
              } else {
                for (uint32_t j = 0; j < pl; ++j) vals_.push_back(Unknown());
              }
            }
            vals_.resize(slot_[id] + leaves);
          }
          is_const_[id] = 1;
        }
        break;
      case 48: case 49: case 50: case 51: case 52:  // spec constants
        if (wc >= 3 && id_ok(a[2])) {
          is_spec_[a[2]] = 1;
          type_of_[a[2]] = a[1];
          slot_[a[2]] = uint32_t(vals_.size());
          vals_.resize(vals_.size() + std::min<uint32_t>(TypeLeaves(a[1]), kMaxLeaves));
        }
        break;
      case 59:  // OpVariable
        if (wc >= 4 && id_ok(a[1]) && id_ok(a[2])) {
          Var v;
          v.id = a[2];
          v.storage = a[3];
          v.type = types_[a[1]].elem;
          v.init = wc >= 5 ? a[4] : 0;
          type_of_[a[2]] = a[1];
          var_of_[a[2]] = int32_t(vars_.size());
          vars_.push_back(v);
        }
        if (in_main && id_ok(a[2])) {
          def_main_[a[2]] = int32_t(main_.size());
          main_.push_back({uint16_t(op), uint16_t(wc), uint32_t(i)});
        }
        break;
      case 54:  // OpFunction
        if (wc >= 3 && a[2] == entry && entry) in_main = true;
        break;
      case 56:
        in_main = false;
        break;
      default:
        break;
    }
    if (in_main && op != 59 && op != 54) {
      // Result-bearing instruction layout: most have (type, result); labels only a result.
      if (op == 248 && wc >= 2) label_at_[a[1]] = uint32_t(main_.size());
      main_.push_back({uint16_t(op), uint16_t(wc), uint32_t(i)});
      const uint32_t idx = uint32_t(main_.size() - 1);
      // Ops with result type + result id at words 1, 2.
      const bool has_result =
          !(op == 62 || op == 248 || op == 249 || op == 250 || op == 251 || op == 252 ||
            op == 253 || op == 254 || op == 255 || op == 246 || op == 247 || op == 63 ||
            op == 4416 || op == 8 || op == 317 || op == 5 || op == 6 || op == 7 || op == 71 ||
            op == 72 || op == 224 || op == 225 || op == 228 || op == 99 || op == 256 ||
            op == 257);
      if (has_result && wc >= 3 && id_ok(a[2]) && id_ok(a[1])) {
        def_main_[a[2]] = int32_t(idx);
        type_of_[a[2]] = a[1];
      }
    }
    i += wc;
  }
  if (!entry || main_.empty()) {
    refuse_ = kNoMain;
    return false;
  }
  // Variables: roles and memory.
  mem_leaves_ = 0;
  for (size_t vi = 0; vi < vars_.size(); ++vi) {
    Var& v = vars_[vi];
    const uint32_t sc = v.storage;
    if (sc == 7 || sc == 6 || sc == 3) {  // Function, Private, Output
      v.role = 0;
      v.leaves = TypeLeaves(v.type);
      if (v.leaves > (1u << 16)) v.role = 5;
      v.leaf_off = mem_leaves_;
      if (v.role == 0) mem_leaves_ += v.leaves;
    } else if (sc == 2 && set_[v.id] == 2 && binding_[v.id] <= 2) {  // Uniform, set 2
      v.role = 1;
      v.bank = uint8_t(binding_[v.id]);
    } else if (sc == 9) {
      v.role = 2;
    } else if (sc == 1) {
      v.role = location_[v.id] == 0 && builtin_[v.id] == UINT32_MAX ? 3 : 4;
      if (v.role == 3) {
        const Type& t = types_[v.type];
        const bool fvec = (t.k == 5 && types_[t.elem].k == 4 && types_[t.elem].width == 32 &&
                           t.count <= 4) ||
                          (t.k == 4 && t.width == 32);
        if (!fvec) v.role = 4;
        else position_input_ = uint32_t(vi + 1);
      }
    } else {
      v.role = 5;
    }
    if (sc == 3 && v.role == 0) {
      if (builtin_[v.id] == 0) {
        position_var_ = uint32_t(vi + 1);
        position_leaf_ = 0;
      } else if (types_[v.type].k == 8) {
        const Type& st = types_[v.type];
        uint32_t off = 0;
        for (uint32_t m = 0; m < st.members.size(); ++m) {
          const auto b = member_builtin_.find(Key(v.type, m));
          if (b != member_builtin_.end() && b->second == 0) {
            position_var_ = uint32_t(vi + 1);
            position_leaf_ = off;
          }
          off += TypeLeaves(st.members[m]);
        }
      }
    }
  }
  if (!position_var_) {
    refuse_ = kNoPosition;
    return false;
  }
  // Value slots for main's results (non-pointer types).
  for (size_t idx = 0; idx < main_.size(); ++idx) {
    const Inst& in = main_[idx];
    if (in.wc < 3) continue;
    const uint32_t id = w_[in.off + 2];
    if (id >= bound_ || def_main_[id] != int32_t(idx) || in.op == 59) continue;
    const uint32_t type = type_of_[id];
    if (type >= bound_ || types_[type].k == 9 || types_[type].k == 0 || types_[type].k == 1)
      continue;
    const uint32_t leaves = TypeLeaves(type);
    if (leaves == 0 || leaves > kMaxLeaves) continue;
    slot_[id] = uint32_t(vals_.size());
    vals_.resize(vals_.size() + leaves);
  }
  // Memory initial values.
  mem_init_.assign(mem_leaves_, Unknown());
  for (const Var& v : vars_) {
    if (v.role != 0 || !v.init || v.init >= bound_ || slot_[v.init] == UINT32_MAX) continue;
    for (uint32_t k = 0; k < v.leaves; ++k) mem_init_[v.leaf_off + k] = vals_[slot_[v.init] + k];
  }
  // ---- slice ----
  in_slice_.assign(main_.size(), 0);
  std::unordered_map<int32_t, std::vector<uint32_t>> stores;  // var -> store instructions
  for (uint32_t idx = 0; idx < main_.size(); ++idx) {
    const Inst& in = main_[idx];
    if (in.op == 57) {
      refuse_ = kCall;
      return false;
    }
    if (in.op == 63) {
      refuse_ = kCopyMemory;
      return false;
    }
    if (in.op == 62 && in.wc >= 3) {
      bool psb = false;
      const int32_t root = RootVar(w_[in.off + 1], &psb);
      if (root < 0) {
        if (psb) continue;  // a store to bank memory: not read back by the slice (refused below if so)
        refuse_ = kStorePtr;
        return false;
      }
      stores[root].push_back(idx);
    }
  }
  std::vector<uint32_t> work;
  const auto need_inst = [&](uint32_t idx) {
    if (!in_slice_[idx]) {
      in_slice_[idx] = 1;
      work.push_back(idx);
    }
  };
  const auto need_id = [&](uint32_t id) {
    if (id < bound_ && def_main_[id] >= 0) need_inst(uint32_t(def_main_[id]));
  };
  for (uint32_t idx : stores[int32_t(position_var_ - 1)]) need_inst(idx);
  for (uint32_t idx = 0; idx < main_.size(); ++idx)
    if (main_[idx].op == 250 || main_[idx].op == 251) need_inst(idx);
  std::vector<uint8_t> var_done(vars_.size(), 0);
  while (!work.empty()) {
    const uint32_t idx = work.back();
    work.pop_back();
    const Inst& in = main_[idx];
    const uint32_t* a = w_ + in.off;
    const uint32_t wc = in.wc;
    switch (in.op) {
      case 81: if (wc > 3) need_id(a[3]); break;                       // CompositeExtract
      case 82: if (wc > 4) { need_id(a[3]); need_id(a[4]); } break;    // CompositeInsert
      case 79: if (wc > 4) { need_id(a[3]); need_id(a[4]); } break;    // VectorShuffle
      case 12: for (uint32_t k = 5; k < wc; ++k) need_id(a[k]); break; // ExtInst
      case 62: if (wc > 2) { need_id(a[1]); need_id(a[2]); } break;   // Store
      case 245: for (uint32_t k = 3; k + 1 < wc; k += 2) need_id(a[k]); break;  // Phi
      case 250: case 251: if (wc > 1) need_id(a[1]); break;
      case 59: if (wc > 4) need_id(a[4]); break;
      case 61: {  // Load
        if (wc > 3) need_id(a[3]);
        bool psb = false;
        const int32_t root = wc > 3 ? RootVar(a[3], &psb) : -1;
        if (root < 0) {
          if (!psb) {
            refuse_ = kLoadPtr;
            return false;
          }
          break;
        }
        if (vars_[root].role == 0 && !var_done[root]) {
          var_done[root] = 1;
          for (uint32_t s : stores[root]) need_inst(s);
        }
        break;
      }
      default:
        for (uint32_t k = 3; k < wc; ++k) need_id(a[k]);
        break;
    }
  }
  slice_count_ = 0;
  for (uint32_t idx = 0; idx < main_.size(); ++idx) {
    if (!in_slice_[idx]) continue;
    ++slice_count_;
    const Inst& in = main_[idx];
    if (in.wc >= 3 && in.op != 62 && in.op != 250 && in.op != 251) {
      const uint32_t id = w_[in.off + 2], type = w_[in.off + 1];
      if (id < bound_ && def_main_[id] == int32_t(idx)) {
        if (relaxed_[id] && type < bound_) {
          uint32_t base = type;
          while (base < bound_ && (types_[base].k == 5 || types_[base].k == 6)) base = types_[base].elem;
          if (base < bound_ && types_[base].k == 4) {
            refuse_ = kRelaxed;
            return false;
          }
        }
        if (type < bound_ && types_[type].k != 9 && types_[type].k != 1 && slot_[id] == UINT32_MAX &&
            TypeLeaves(type) > kMaxLeaves) {
          refuse_ = kTooBig;
          return false;
        }
      }
    }
    // Spec constants / 16-bit floats used by the slice.
    for (uint32_t k = 1; k < in.wc; ++k) {
      const uint32_t id = w_[in.off + k];
      if (id < bound_ && is_spec_[id] && slot_[id] != UINT32_MAX) {
        refuse_ = kSpec;
        return false;
      }
    }
    if (saw_half && in.wc >= 2) {
      const uint32_t type = w_[in.off + 1];
      uint32_t base = type;
      while (base < bound_ && (types_[base].k == 5 || types_[base].k == 6)) base = types_[base].elem;
      if (base < bound_ && types_[base].k == 4 && types_[base].width != 32 && in.op != 62) {
        refuse_ = kHalf;
        return false;
      }
    }
  }
  mem_.assign(mem_leaves_, Unknown());
  refuse_ = kOk;
  return true;
}

// One slice instruction. False: stop (why set).
inline bool NdVsSlice::Exec(uint32_t idx, const NdSliceBanks& banks, uint8_t* why) {
  const Inst& in = main_[idx];
  const uint32_t* a = w_ + in.off;
  const uint32_t wc = in.wc;
  const uint32_t op = in.op;
  if (op == 62) {  // Store
    if (wc < 3) return true;
    const Ptr& p = ptrs_[a[1]];
    const uint32_t obj = a[2];
    if (p.kind == kPtrMem) {
      const uint32_t leaves = TypeLeaves(p.type);
      const Leaf* v = Val(obj);
      for (uint32_t k = 0; k < leaves; ++k)
        mem_[uint32_t(p.off) + k] = v ? v[k] : Unknown();
    } else if (p.var >= 0 && vars_[p.var].role == 0) {  // unknown spot of a variable: clobber it
      const Var& var = vars_[p.var];
      for (uint32_t k = 0; k < var.leaves; ++k) mem_[var.leaf_off + k] = Unknown();
    }
    return true;
  }
  if (wc < 3) return true;
  const uint32_t type = a[1], id = a[2];
  if (id >= bound_) return true;
  const uint32_t leaves = TypeLeaves(type);
  // Pointer results.
  if (type < bound_ && types_[type].k == 9) {
    Ptr r;
    r.type = types_[type].elem;
    switch (op) {
      case 59: {  // a Function variable (also handled at entry)
        const int32_t vi = var_of_[id];
        if (vi >= 0 && vars_[vi].role == 0) {
          r.kind = kPtrMem;
          r.var = vi;
          r.off = vars_[vi].leaf_off;
        }
        break;
      }
      case 65: case 66: {
        const Ptr& base = ptrs_[a[3]];
        r = base;
        r.type = base.type;
        bool ok = base.kind != kPtrUnknown;
        for (uint32_t k = 4; k < wc && ok; ++k) {
          const Leaf* iv = Val(a[k]);
          if (!iv || iv->kind != kInt) {
            ok = false;
            break;
          }
          const uint64_t index = iv->i;
          const Type& t = types_[r.type];
          if (r.kind == kPtrMem || r.kind == kPtrInput) {
            uint32_t off = 0, sub = 0;
            if (index > 0xFFFFFFFFull || !LeafPath(r.type, uint32_t(index), off, sub)) {
              ok = false;
              break;
            }
            r.off += off;
            r.type = sub;
          } else if (r.kind == kPtrBank || r.kind == kPtrPush) {
            switch (t.k) {
              case 8: {
                if (index >= t.members.size()) { ok = false; break; }
                const auto o = member_offset_.find(Key(r.type, uint32_t(index)));
                if (o == member_offset_.end()) { ok = false; break; }
                const auto s = member_mstride_.find(Key(r.type, uint32_t(index)));
                const auto rm = member_row_major_.find(Key(r.type, uint32_t(index)));
                r.off += o->second;
                r.mstride = s != member_mstride_.end() ? s->second : 0;
                r.row_major = rm != member_row_major_.end() && rm->second;
                r.type = t.members[uint32_t(index)];
                break;
              }
              case 7: case 10: {
                const uint32_t stride = array_stride_[r.type];
                if (!stride || (t.k == 7 && index >= t.count) || index > (1u << 24)) { ok = false; break; }
                r.off += int64_t(index) * stride;
                r.type = t.elem;
                break;
              }
              case 6: {
                if (index >= t.count || !r.mstride) { ok = false; break; }
                if (r.row_major) { ok = false; break; }  // a column of a row-major matrix: not contiguous
                r.off += int64_t(index) * r.mstride;
                r.type = t.elem;
                r.mstride = 0;
                break;
              }
              case 5: {
                if (index >= t.count) { ok = false; break; }
                r.off += int64_t(index) * (types_[t.elem].width == 64 ? 8 : 4);
                r.type = t.elem;
                break;
              }
              default:
                ok = false;
                break;
            }
          } else {
            ok = false;
          }
        }
        if (!ok) {
          const int32_t var = r.var;
          r = Ptr{};
          r.var = var;
        }
        break;
      }
      case 83:
        r = ptrs_[a[3]];
        break;
      case 120: case 124: {  // ConvertUToPtr / Bitcast of a bank address
        const Leaf* v = Val(a[3]);
        if (v && v->kind == kAddr && types_[type].storage == 5349) {
          r.kind = kPtrBank;
          r.bank = v->bank;
          r.off = int64_t(v->i);
          r.type = types_[type].elem;
        }
        break;
      }
      default:
        break;
    }
    ptrs_[id] = r;
    return true;
  }
  Leaf* out = Val(id);
  if (!out) return true;  // no slot (too big / void): never read
  if (leaves > kMaxLeaves) return true;
  scratch_.assign(leaves, Unknown());
  Leaf* res = scratch_.data();
  const auto in_leaves = [&](uint32_t operand) -> const Leaf* { return Val(operand); };
  const auto operand_leaves = [&](uint32_t operand) {
    return operand < bound_ ? TypeLeaves(type_of_[operand]) : 0u;
  };
  const auto float_width_ok = [&]() {
    uint32_t base = type;
    while (base < bound_ && (types_[base].k == 5 || types_[base].k == 6)) base = types_[base].elem;
    return base < bound_ && (types_[base].k != 4 || types_[base].width == 32);
  };
  const auto elem_width = [&]() -> uint32_t {
    uint32_t base = type;
    while (base < bound_ && (types_[base].k == 5 || types_[base].k == 6)) base = types_[base].elem;
    if (base >= bound_) return 32;
    return types_[base].k == 2 ? 1 : types_[base].width;
  };
  const auto binary = [&](auto f) {
    const Leaf* x = in_leaves(a[3]);
    const Leaf* y = in_leaves(a[4]);
    if (!x || !y) return;
    for (uint32_t k = 0; k < leaves; ++k) res[k] = f(x[k], y[k]);
  };
  const auto unary = [&](auto f) {
    const Leaf* x = in_leaves(a[3]);
    if (!x) return;
    for (uint32_t k = 0; k < leaves; ++k) res[k] = f(x[k]);
  };
  const auto ib = [&](auto f) {  // integer binary on known ints
    const uint32_t width = elem_width();
    binary([&](const Leaf& x, const Leaf& y) {
      if (x.kind != kInt || y.kind != kInt) return Unknown();
      bool ok = true;
      const uint64_t v = f(x, y, width, ok);
      return ok ? IntLeaf(v, width) : Unknown();
    });
  };
  const auto fcmp = [&](auto f) {  // float compare: known only when the intervals decide it
    binary([&](const Leaf& x, const Leaf& y) {
      if (!IsConstF(x) || !IsConstF(y)) return Unknown();
      int r = f(x.f.c[4] - x.f.e[4], x.f.c[4] + x.f.e[4], y.f.c[4] - y.f.e[4], y.f.c[4] + y.f.e[4]);
      if (r >= 0 && (x.tape | y.tape))
        if (NdSliceTapeSink* sink = NdSliceTapeTls()) sink->GuardFCmp(op, TapeArg(x), TapeArg(y), r != 0);
      return r < 0 ? Unknown() : IntLeaf(uint64_t(r), 1);
    });
  };
  if (!float_width_ok() && op != 61) {
    // 16 / 64-bit floats: unknown.
  } else switch (op) {
    case 61: {  // Load
      const Ptr& p = ptrs_[a[3]];
      switch (p.kind) {
        case kPtrMem:
          for (uint32_t k = 0; k < leaves; ++k) res[k] = mem_[uint32_t(p.off) + k];
          break;
        case kPtrBank: {
          std::vector<Leaf> tmp;
          tmp.reserve(leaves);
          ReadBank(p.type, banks.bank[p.bank], banks.bank_size[p.bank], p.off, p.mstride,
                   p.row_major, p.bank, nullptr, tmp);
          for (uint32_t k = 0; k < leaves && k < tmp.size(); ++k) res[k] = tmp[k];
          break;
        }
        case kPtrPush: {
          std::vector<Leaf> tmp;
          tmp.reserve(leaves);
          ReadBank(p.type, nullptr, 0, p.off, p.mstride, p.row_major, 0xFF, banks.eye_block, tmp);
          for (uint32_t k = 0; k < leaves && k < tmp.size(); ++k) res[k] = tmp[k];
          break;
        }
        case kPtrInput:
          for (uint32_t k = 0; k < leaves; ++k) {
            const int64_t comp = p.off + k;
            if (comp < 0 || comp >= 4) continue;
            Leaf l;
            l.kind = kFloat;
            for (int j = 0; j < 5; ++j) l.f.c[j] = l.f.m[j] = l.f.e[j] = 0.0;
            l.f.c[comp] = 1.0;
            l.f.m[comp] = 1.0;
            if (NdSliceTapeSink* sink = NdSliceTapeTls()) l.tape = sink->Position(uint32_t(comp));
            res[k] = l;
          }
          break;
        default:
          break;
      }
      break;
    }
    case 83: unary([](const Leaf& x) { return x; }); break;  // CopyObject
    case 80: {  // CompositeConstruct
      uint32_t at = 0;
      for (uint32_t k = 3; k < wc && at < leaves; ++k) {
        const Leaf* p = in_leaves(a[k]);
        const uint32_t pl = operand_leaves(a[k]);
        for (uint32_t j = 0; j < pl && at < leaves; ++j, ++at) res[at] = p ? p[j] : Unknown();
      }
      break;
    }
    case 81: {  // CompositeExtract
      const Leaf* p = in_leaves(a[3]);
      if (!p) break;
      uint32_t off = 0, sub = type_of_[a[3]];
      bool ok = true;
      for (uint32_t k = 4; k < wc && ok; ++k) ok = LeafPath(sub, a[k], off, sub);
      if (ok)
        for (uint32_t k = 0; k < leaves; ++k) res[k] = p[off + k];
      break;
    }
    case 82: {  // CompositeInsert
      const Leaf* obj = in_leaves(a[3]);
      const Leaf* comp = in_leaves(a[4]);
      if (!comp) break;
      for (uint32_t k = 0; k < leaves; ++k) res[k] = comp[k];
      uint32_t off = 0, sub = type;
      bool ok = true;
      for (uint32_t k = 5; k < wc && ok; ++k) ok = LeafPath(sub, a[k], off, sub);
      const uint32_t ol = TypeLeaves(sub);
      for (uint32_t k = 0; k < ol && off + k < leaves; ++k)
        res[off + k] = ok && obj ? obj[k] : Unknown();
      break;
    }
    case 79: {  // VectorShuffle
      const Leaf* x = in_leaves(a[3]);
      const Leaf* y = in_leaves(a[4]);
      const uint32_t nx = operand_leaves(a[3]);
      for (uint32_t k = 5; k < wc && k - 5 < leaves; ++k) {
        const uint32_t c = a[k];
        if (c == 0xFFFFFFFFu) continue;
        res[k - 5] = c < nx ? (x ? x[c] : Unknown()) : (y ? y[c - nx] : Unknown());
      }
      break;
    }
    case 77: {  // VectorExtractDynamic
      const Leaf* x = in_leaves(a[3]);
      const Leaf* i = in_leaves(a[4]);
      if (x && i && i->kind == kInt && i->i < operand_leaves(a[3])) res[0] = x[i->i];
      break;
    }
    case 78: {  // VectorInsertDynamic
      const Leaf* x = in_leaves(a[3]);
      const Leaf* c = in_leaves(a[4]);
      const Leaf* i = in_leaves(a[5]);
      if (x && c && i && i->kind == kInt && i->i < leaves) {
        for (uint32_t k = 0; k < leaves; ++k) res[k] = x[k];
        res[i->i] = c[0];
      }
      break;
    }
    case 127: unary([](const Leaf& x) {  // FNegate
      if (x.kind != kFloat) return Unknown();
      Leaf r = x;
      for (int k = 0; k < 5; ++k) r.f.c[k] = -r.f.c[k];
      return Taped(NdSliceTapeSink::kNeg, r, x);
    }); break;
    case 129: binary([](const Leaf& x, const Leaf& y) { return Add(x, y, 1.0); }); break;
    case 131: binary([](const Leaf& x, const Leaf& y) { return Add(x, y, -1.0); }); break;
    case 133: binary([](const Leaf& x, const Leaf& y) { return Mul(x, y); }); break;
    case 136: binary([](const Leaf& x, const Leaf& y) { return Div(x, y); }); break;
    case 142: case 143: {  // VectorTimesScalar, MatrixTimesScalar
      const Leaf* x = in_leaves(a[3]);
      const Leaf* s = in_leaves(a[4]);
      if (x && s)
        for (uint32_t k = 0; k < leaves; ++k) res[k] = Mul(x[k], s[0]);
      break;
    }
    case 148: {  // Dot
      const Leaf* x = in_leaves(a[3]);
      const Leaf* y = in_leaves(a[4]);
      const uint32_t n = operand_leaves(a[3]);
      if (!x || !y || !n) break;
      Leaf acc = Mul(x[0], y[0]);
      for (uint32_t k = 1; k < n; ++k) acc = Add(acc, Mul(x[k], y[k]), 1.0);
      res[0] = acc;
      break;
    }
    // The stereo tail (stereo_spirv.h): m * p + o reaches here (eye block m) and FAdd above; the
    // K1-S tail p + o is FAdd alone (Add, with one rounding charged instead of the matrix's 4 + 1:
    // the same c form, a smaller e; host test quest/m28/tests/k1_tests.cpp evaluates both).
    case 145: {  // MatrixTimesVector: r_i = sum_j M[j][i] v_j (columns)
      const Leaf* m = in_leaves(a[3]);
      const Leaf* v = in_leaves(a[4]);
      const Type& mt = types_[type_of_[a[3]]];
      if (!m || !v || mt.k != 6) break;
      const uint32_t rows = types_[mt.elem].count, cols = mt.count;
      for (uint32_t i = 0; i < rows && i < leaves; ++i) {
        Leaf acc = Mul(m[i], v[0]);
        for (uint32_t j = 1; j < cols; ++j) acc = Add(acc, Mul(m[j * rows + i], v[j]), 1.0);
        res[i] = acc;
      }
      break;
    }
    case 144: {  // VectorTimesMatrix: r_j = dot(v, M[j])
      const Leaf* v = in_leaves(a[3]);
      const Leaf* m = in_leaves(a[4]);
      const Type& mt = types_[type_of_[a[4]]];
      if (!m || !v || mt.k != 6) break;
      const uint32_t rows = types_[mt.elem].count, cols = mt.count;
      for (uint32_t j = 0; j < cols && j < leaves; ++j) {
        Leaf acc = Mul(v[0], m[j * rows]);
        for (uint32_t i = 1; i < rows; ++i) acc = Add(acc, Mul(v[i], m[j * rows + i]), 1.0);
        res[j] = acc;
      }
      break;
    }
    case 146: {  // MatrixTimesMatrix: (A B)[c][r] = sum_k A[k][r] B[c][k]
      const Leaf* x = in_leaves(a[3]);
      const Leaf* y = in_leaves(a[4]);
      const Type& at = types_[type_of_[a[3]]];
      const Type& bt = types_[type_of_[a[4]]];
      if (!x || !y || at.k != 6 || bt.k != 6) break;
      const uint32_t rows = types_[at.elem].count, inner = at.count, cols = bt.count;
      for (uint32_t c = 0; c < cols; ++c)
        for (uint32_t r = 0; r < rows; ++r) {
          if (c * rows + r >= leaves) break;
          Leaf acc = Mul(x[r], y[c * inner]);
          for (uint32_t k = 1; k < inner; ++k) acc = Add(acc, Mul(x[k * rows + r], y[c * inner + k]), 1.0);
          res[c * rows + r] = acc;
        }
      break;
    }
    case 12: {  // ExtInst
      if (wc < 5 || a[3] != glsl_set_ || !glsl_set_) break;
      const uint32_t fn = a[4];
      const auto arg = [&](uint32_t k) { return 5 + k < wc ? in_leaves(a[5 + k]) : nullptr; };
      const Leaf* x = arg(0);
      if (!x) break;
      if ((fn == 37 || fn == 40 || fn == 79 || fn == 80) && wc >= 7) {  // FMin FMax NMin NMax
        const Leaf* y = arg(1);
        if (a[5] == a[6]) {  // the same id: identity (x for any finite x; NaN stays NaN)
          for (uint32_t k = 0; k < leaves; ++k) res[k] = x[k];
          break;
        }
        if (!y) break;
        for (uint32_t k = 0; k < leaves; ++k) {
          if (!IsConstF(x[k]) || !IsConstF(y[k])) continue;
          const bool mx = fn == 40 || fn == 80;
          const double v = mx ? std::max(x[k].f.c[4], y[k].f.c[4]) : std::min(x[k].f.c[4], y[k].f.c[4]);
          res[k] = Taped(mx ? NdSliceTapeSink::kMax : NdSliceTapeSink::kMin,
                         ConstUnary(v, v, 1.0, std::max(x[k].f.e[4], y[k].f.e[4]), 0.0), x[k], &y[k]);
        }
        break;
      }
      for (uint32_t k = 0; k < leaves; ++k) {
        if (!IsConstF(x[k])) continue;
        const double v = x[k].f.c[4], e = x[k].f.e[4];
        switch (fn) {
          case 4:  // FAbs
            res[k] = Taped(NdSliceTapeSink::kAbs, ConstUnary(v, std::fabs(v), 1.0, e, 0.0), x[k]);
            break;
          case 8:  // Floor
            if (std::floor(v - e) == std::floor(v + e))
              res[k] = Taped(NdSliceTapeSink::kFloor, FloatConst(std::floor(v)), x[k]);
            break;
          case 31:  // Sqrt
            if (v - e > 0)
              res[k] = Taped(NdSliceTapeSink::kSqrt,
                             ConstUnary(v, std::sqrt(v), 0.5 / std::sqrt(v - e), e, kUDiv), x[k]);
            break;
          case 32:  // InverseSqrt
            if (v - e > 0)
              res[k] = Taped(NdSliceTapeSink::kRsqrt,
                             ConstUnary(v, 1.0 / std::sqrt(v), 0.5 * std::pow(v - e, -1.5), e, kUDiv),
                             x[k]);
            break;
          case 43: case 81: {  // FClamp / NClamp (x, lo, hi) on constants
            const Leaf* lo = arg(1);
            const Leaf* hi = arg(2);
            if (lo && hi && IsConstF(lo[k]) && IsConstF(hi[k])) {
              const double r = std::min(std::max(v, lo[k].f.c[4]), hi[k].f.c[4]);
              res[k] = Taped(NdSliceTapeSink::kClamp,
                             ConstUnary(v, r, 1.0, std::max({e, lo[k].f.e[4], hi[k].f.e[4]}), 0.0),
                             x[k], &lo[k], &hi[k]);
            }
            break;
          }
          case 50: {  // Fma
            const Leaf* y = arg(1);
            const Leaf* z = arg(2);
            if (y && z) res[k] = Add(Mul(x[k], y[k]), z[k], 1.0);
            break;
          }
          default:
            break;
        }
      }
      if (fn == 50) {  // Fma on affine operands (one factor constant)
        const Leaf* y = arg(1);
        const Leaf* z = arg(2);
        if (y && z)
          for (uint32_t k = 0; k < leaves; ++k)
            if (res[k].kind == kUnknown) res[k] = Add(Mul(x[k], y[k]), z[k], 1.0);
      }
      break;
    }
    // ---- integers ----
    case 128: {  // IAdd (bank address + offset too)
      const Leaf* x = in_leaves(a[3]);
      const Leaf* y = in_leaves(a[4]);
      if (!x || !y) break;
      const uint32_t width = elem_width();
      for (uint32_t k = 0; k < leaves; ++k) {
        if (x[k].kind == kInt && y[k].kind == kInt) {
          res[k] = IntLeaf(x[k].i + y[k].i, width);
        } else if (x[k].kind == kAddr && y[k].kind == kInt) {
          res[k] = x[k];
          res[k].i = x[k].i + y[k].i;
        } else if (y[k].kind == kAddr && x[k].kind == kInt) {
          res[k] = y[k];
          res[k].i = y[k].i + x[k].i;
        }
      }
      break;
    }
    case 130: ib([](const Leaf& x, const Leaf& y, uint32_t, bool&) { return x.i - y.i; }); break;
    case 132: ib([](const Leaf& x, const Leaf& y, uint32_t, bool&) { return x.i * y.i; }); break;
    case 134: ib([](const Leaf& x, const Leaf& y, uint32_t, bool& ok) {
      ok = y.i != 0; return ok ? x.i / y.i : 0; }); break;
    case 135: ib([](const Leaf& x, const Leaf& y, uint32_t w, bool& ok) {
      const int64_t b = Signed(y.i, w); ok = b != 0;
      return ok ? uint64_t(Signed(x.i, w) / b) : 0; }); break;
    case 137: ib([](const Leaf& x, const Leaf& y, uint32_t, bool& ok) {
      ok = y.i != 0; return ok ? x.i % y.i : 0; }); break;
    case 138: ib([](const Leaf& x, const Leaf& y, uint32_t w, bool& ok) {
      const int64_t b = Signed(y.i, w); ok = b != 0;
      return ok ? uint64_t(Signed(x.i, w) % b) : 0; }); break;
    case 194: ib([](const Leaf& x, const Leaf& y, uint32_t w, bool&) {
      return y.i >= w ? 0 : Mask(x.i, w) >> y.i; }); break;
    case 195: ib([](const Leaf& x, const Leaf& y, uint32_t w, bool&) {
      return uint64_t(Signed(x.i, w) >> std::min<uint64_t>(y.i, 63)); }); break;
    case 196: ib([](const Leaf& x, const Leaf& y, uint32_t w, bool&) {
      return y.i >= w ? 0 : x.i << y.i; }); break;
    case 197: ib([](const Leaf& x, const Leaf& y, uint32_t, bool&) { return x.i | y.i; }); break;
    case 198: ib([](const Leaf& x, const Leaf& y, uint32_t, bool&) { return x.i ^ y.i; }); break;
    case 199: ib([](const Leaf& x, const Leaf& y, uint32_t, bool&) { return x.i & y.i; }); break;
    case 200: { const uint32_t width = elem_width();
      unary([&](const Leaf& x) { return x.kind == kInt ? IntLeaf(~x.i, width) : Unknown(); }); break; }
    case 126: { const uint32_t width = elem_width();
      unary([&](const Leaf& x) { return x.kind == kInt ? IntLeaf(0 - x.i, width) : Unknown(); }); break; }
    // comparisons (int)
    case 170: case 171: case 172: case 173: case 174: case 175: case 176: case 177: case 178: case 179: {
      const uint32_t w = operand_leaves(a[3]) ? (types_[type_of_[a[3]]].k == 5
                                                     ? types_[types_[type_of_[a[3]]].elem].width
                                                     : types_[type_of_[a[3]]].width)
                                              : 32;
      binary([&](const Leaf& x, const Leaf& y) {
        if (x.kind != kInt || y.kind != kInt) return Unknown();
        const uint64_t ux = Mask(x.i, w), uy = Mask(y.i, w);
        const int64_t sx = Signed(x.i, w), sy = Signed(y.i, w);
        bool r = false;
        switch (op) {
          case 170: r = ux == uy; break;
          case 171: r = ux != uy; break;
          case 172: r = ux > uy; break;
          case 173: r = sx > sy; break;
          case 174: r = ux >= uy; break;
          case 175: r = sx >= sy; break;
          case 176: r = ux < uy; break;
          case 177: r = sx < sy; break;
          case 178: r = ux <= uy; break;
          default: r = sx <= sy; break;
        }
        return IntLeaf(r, 1);
      });
      break;
    }
    // comparisons (float, ordered / unordered alike: constants are never NaN here)
    case 180: case 181: fcmp([](double xl, double xh, double yl, double yh) {
      if (xl == xh && yl == yh) return int(xl == yl);
      return (xh < yl || yh < xl) ? 0 : -1; }); break;
    case 182: case 183: fcmp([](double xl, double xh, double yl, double yh) {
      if (xl == xh && yl == yh) return int(xl != yl);
      return (xh < yl || yh < xl) ? 1 : -1; }); break;
    case 184: case 185: fcmp([](double xl, double xh, double yl, double yh) {
      return xh < yl ? 1 : xl >= yh ? 0 : -1; }); break;
    case 186: case 187: fcmp([](double xl, double xh, double yl, double yh) {
      return xl > yh ? 1 : xh <= yl ? 0 : -1; }); break;
    case 188: case 189: fcmp([](double xl, double xh, double yl, double yh) {
      return xh <= yl ? 1 : xl > yh ? 0 : -1; }); break;
    case 190: case 191: fcmp([](double xl, double xh, double yl, double yh) {
      return xl >= yh ? 1 : xh < yl ? 0 : -1; }); break;
    // logical
    case 164: case 165: case 166: case 167:
      binary([&](const Leaf& x, const Leaf& y) {
        if (x.kind != kInt || y.kind != kInt) return Unknown();
        const bool bx = x.i & 1, by = y.i & 1;
        return IntLeaf(op == 164 ? bx == by : op == 165 ? bx != by : op == 166 ? (bx || by) : (bx && by), 1);
      });
      break;
    case 168: unary([](const Leaf& x) { return x.kind == kInt ? IntLeaf(!(x.i & 1), 1) : Unknown(); }); break;
    case 154: case 155: {  // Any / All
      const Leaf* x = in_leaves(a[3]);
      const uint32_t n = operand_leaves(a[3]);
      if (!x) break;
      bool known = true, any = false, all = true;
      for (uint32_t k = 0; k < n; ++k) {
        if (x[k].kind != kInt) known = false;
        any |= (x[k].i & 1) != 0;
        all &= (x[k].i & 1) != 0;
      }
      if (known) res[0] = IntLeaf(op == 154 ? any : all, 1);
      break;
    }
    case 169: {  // Select
      const Leaf* c = in_leaves(a[3]);
      const Leaf* x = in_leaves(a[4]);
      const Leaf* y = in_leaves(a[5]);
      const uint32_t nc = operand_leaves(a[3]);
      if (!c || !x || !y) break;
      for (uint32_t k = 0; k < leaves; ++k) {
        const Leaf& ck = c[nc == 1 ? 0 : k];
        if (ck.kind == kInt) res[k] = (ck.i & 1) ? x[k] : y[k];
      }
      break;
    }
    // conversions
    case 109: case 110: {  // ConvertFToU / ConvertFToS (truncation)
      const uint32_t width = elem_width();
      unary([&](const Leaf& x) {
        if (!IsConstF(x)) return Unknown();
        const double lo = std::trunc(x.f.c[4] - x.f.e[4]), hi = std::trunc(x.f.c[4] + x.f.e[4]);
        if (lo != hi || std::fabs(lo) > 9.0e15) return Unknown();
        if (x.tape)
          if (NdSliceTapeSink* sink = NdSliceTapeTls())
            sink->GuardFToI(TapeArg(x), op == 110, width, Mask(uint64_t(int64_t(lo)), width));
        return IntLeaf(uint64_t(int64_t(lo)), width);
      });
      break;
    }
    case 111: case 112: {  // ConvertSToF / ConvertUToF
      const uint32_t w = types_[type_of_[a[3]]].k == 5 ? types_[types_[type_of_[a[3]]].elem].width
                                                       : types_[type_of_[a[3]]].width;
      unary([&](const Leaf& x) {
        if (x.kind != kInt) return Unknown();
        const double v = op == 111 ? double(Signed(x.i, w)) : double(Mask(x.i, w));
        Leaf r = FloatConst(double(float(v)));
        if (r.kind == kFloat && double(float(v)) != v) r.f.e[4] = std::fabs(v) * kU;
        return r;
      });
      break;
    }
    case 113: case 114: {  // UConvert / SConvert
      const uint32_t width = elem_width();
      const uint32_t w = types_[type_of_[a[3]]].k == 5 ? types_[types_[type_of_[a[3]]].elem].width
                                                       : types_[type_of_[a[3]]].width;
      unary([&](const Leaf& x) {
        if (x.kind == kAddr && op == 113) return x;
        if (x.kind != kInt) return Unknown();
        return IntLeaf(op == 114 ? uint64_t(Signed(x.i, w)) : Mask(x.i, w), width);
      });
      break;
    }
    case 124: {  // Bitcast (same leaf count; 32-bit words)
      const Leaf* x = in_leaves(a[3]);
      const uint32_t n = operand_leaves(a[3]);
      if (!x) break;
      uint32_t base = type;
      while (base < bound_ && types_[base].k == 5) base = types_[base].elem;
      const bool to_float = base < bound_ && types_[base].k == 4;
      const uint32_t width = elem_width();
      if (n == leaves) {
        for (uint32_t k = 0; k < leaves; ++k) {
          if (to_float) {
            if (x[k].kind == kFloat) {
              res[k] = x[k];
            } else if (x[k].kind == kInt) {
              float f;
              const uint32_t bits = uint32_t(x[k].i);
              std::memcpy(&f, &bits, 4);
              res[k] = FloatConst(double(f));
            }
          } else if (x[k].kind == kInt || x[k].kind == kAddr) {
            res[k] = x[k];
            if (x[k].kind == kInt) res[k] = IntLeaf(x[k].i, width);
          } else if (IsConstF(x[k]) && x[k].f.e[4] == 0.0) {
            const float f = float(x[k].f.c[4]);
            if (double(f) == x[k].f.c[4]) {
              uint32_t bits;
              std::memcpy(&bits, &f, 4);
              res[k] = IntLeaf(bits, width);
              if (x[k].tape)
                if (NdSliceTapeSink* sink = NdSliceTapeTls()) sink->GuardBits(TapeArg(x[k]), bits);
            }
          }
        }
      } else if (n == 2 && leaves == 1 && x[0].kind == kInt && x[1].kind == kInt) {
        res[0] = IntLeaf(uint64_t(uint32_t(x[1].i)) << 32 | uint32_t(x[0].i), 64);
      } else if (n == 1 && leaves == 2 && x[0].kind == kInt) {
        res[0] = IntLeaf(uint32_t(x[0].i), 32);
        res[1] = IntLeaf(uint32_t(x[0].i >> 32), 32);
      }
      break;
    }
    default:
      break;  // anything else: unknown
  }
  for (uint32_t k = 0; k < leaves; ++k) out[k] = res[k];
  (void)why;
  return true;
}

inline bool NdVsSlice::Evaluate(const NdSliceBanks& banks, NdAff out[4], uint8_t* why,
                                 NdSliceTapeSink* sink) {
  uint8_t dummy = 0;
  if (!why) why = &dummy;
  // The sink is reachable from the leaf helpers for this call only.
  struct TapeScope {
    NdSliceTapeSink* saved;
    explicit TapeScope(NdSliceTapeSink* s) : saved(NdSliceTapeTls()) { NdSliceTapeTls() = s; }
    ~TapeScope() { NdSliceTapeTls() = saved; }
  } tape_scope(sink);
  if (refuse_ != kOk) {
    *why = refuse_;
    return false;
  }
  if (!position_input_) {
    *why = kNoInput;
    return false;
  }
  mem_ = mem_init_;
  // Pointers of global variables.
  for (size_t vi = 0; vi < vars_.size(); ++vi) {
    const Var& v = vars_[vi];
    Ptr p;
    p.type = v.type;
    p.var = int32_t(vi);
    switch (v.role) {
      case 0: p.kind = kPtrMem; p.off = v.leaf_off; break;
      case 1: p.kind = kPtrBank; p.bank = v.bank; p.off = 0; break;
      case 2: p.kind = kPtrPush; p.off = 0; break;
      case 3: p.kind = kPtrInput; p.off = 0; break;
      case 4: p.kind = kPtrInputOther; break;
      default: p.kind = kPtrUnknown; break;
    }
    ptrs_[v.id] = p;
  }
  // Execute main: control flow concretely, slice instructions only.
  uint32_t pc = 0, prev_label = 0, cur_label = 0, steps = 0;
  if (main_[0].op == 248) {
    cur_label = w_[main_[0].off + 1];
    pc = 1;
  }
  std::vector<std::pair<uint32_t, std::vector<Leaf>>> phis;
  bool block_start = true;
  while (pc < main_.size()) {
    if (++steps > kMaxSteps) {
      *why = kSteps;
      return false;
    }
    const Inst& in = main_[pc];
    const uint32_t* a = w_ + in.off;
    if (block_start) {
      // Phis of this block, read simultaneously.
      phis.clear();
      uint32_t q = pc;
      while (q < main_.size() && main_[q].op == 245) {
        const Inst& ph = main_[q];
        const uint32_t* pa = w_ + ph.off;
        if (in_slice_[q]) {
          const uint32_t id = pa[2];
          const uint32_t leaves = TypeLeaves(pa[1]);
          std::vector<Leaf> v(leaves, Unknown());
          bool found = false;
          for (uint32_t k = 3; k + 1 < ph.wc; k += 2) {
            if (pa[k + 1] != prev_label) continue;
            found = true;
            if (const Leaf* src = Val(pa[k]))
              for (uint32_t j = 0; j < leaves; ++j) v[j] = src[j];
            else if (types_[pa[1]].k == 9)
              ptrs_[id] = ptrs_[pa[k]];
            break;
          }
          if (!found) {
            *why = kPhi;
            return false;
          }
          phis.emplace_back(id, std::move(v));
        }
        ++q;
      }
      for (auto& [id, v] : phis)
        if (Leaf* dst = Val(id))
          for (uint32_t j = 0; j < v.size(); ++j) dst[j] = v[j];
      pc = q;
      block_start = false;
      continue;
    }
    switch (in.op) {
      case 248:  // Label (fallthrough cannot happen in valid SPIR-V; treat as a branch)
        prev_label = cur_label;
        cur_label = a[1];
        ++pc;
        block_start = true;
        continue;
      case 249: {  // Branch
        const auto it = label_at_.find(a[1]);
        if (it == label_at_.end()) { *why = kBranch; return false; }
        prev_label = cur_label;
        cur_label = a[1];
        pc = it->second + 1;
        block_start = true;
        continue;
      }
      case 250: {  // BranchConditional
        const Leaf* c = Val(a[1]);
        if (!c || c->kind != kInt) { *why = kBranch; return false; }
        const uint32_t target = (c->i & 1) ? a[2] : a[3];
        const auto it = label_at_.find(target);
        if (it == label_at_.end()) { *why = kBranch; return false; }
        prev_label = cur_label;
        cur_label = target;
        pc = it->second + 1;
        block_start = true;
        continue;
      }
      case 251: {  // Switch
        const Leaf* s = Val(a[1]);
        if (!s || s->kind != kInt) { *why = kBranch; return false; }
        const uint32_t width = types_[type_of_[a[1]]].width;
        const uint32_t lit = width == 64 ? 2 : 1;
        uint32_t target = a[2];
        for (uint32_t k = 3; k + lit < in.wc; k += lit + 1) {
          uint64_t v = a[k];
          if (lit == 2) v |= uint64_t(a[k + 1]) << 32;
          if (Mask(v, width) == Mask(s->i, width)) {
            target = a[k + lit];
            break;
          }
        }
        const auto it = label_at_.find(target);
        if (it == label_at_.end()) { *why = kBranch; return false; }
        prev_label = cur_label;
        cur_label = target;
        pc = it->second + 1;
        block_start = true;
        continue;
      }
      case 253: case 254: case 252: case 255: case 4416:  // Return, ReturnValue, Kill, Unreachable, Terminate
        pc = uint32_t(main_.size());
        continue;
      case 59: {  // Function variable: (re)initialise on (each) execution
        const int32_t vi = var_of_[a[2]];
        if (vi >= 0) {
          const Var& v = vars_[vi];
          if (v.role == 0)
            for (uint32_t k = 0; k < v.leaves; ++k) mem_[v.leaf_off + k] = mem_init_[v.leaf_off + k];
        }
        ++pc;
        continue;
      }
      default:
        if (in_slice_[pc] && !Exec(pc, banks, why)) return false;
        ++pc;
        continue;
    }
  }
  const Var& pv = vars_[position_var_ - 1];
  for (int j = 0; j < 4; ++j) {
    const Leaf& l = mem_[pv.leaf_off + position_leaf_ + j];
    if (l.kind != kFloat) {
      *why = kOpaque;
      return false;
    }
    out[j] = l.f;
  }
  if (sink)
    for (uint32_t j = 0; j < 4; ++j) sink->Output(j, TapeArg(mem_[pv.leaf_off + position_leaf_ + j]));
  *why = kOk;
  return true;
}

}  // namespace quest_nd
