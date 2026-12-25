// The affine gl_Position slice of a final VS module (nd_vs_slice.h) recorded once as a TAPE, which
// the GPU (pass T, quest/deferred/geom/nd_gc_tape.comp) replays on any later draw's bank bytes and
// eye block. The CPU then never evaluates the slice per draw (14 us per evaluation in E8).
//
// RECORDING. NdSliceTapeRecorder is an NdSliceTapeSink: NdVsSlice::Evaluate(banks, out, why,
// &recorder) reports every float leaf it reads (bank word, eye float, position component),
// every float operation whose operands depend on those leaves, and every integer / boolean the
// draw's bytes decide. Operations on draw-independent values fold into literals (the leaf's
// tape reference is 0). Leaves of the tape: bank words (VS, PS, shared), eye floats, position
// components, literals. Anything else that depends on the draw (an unsupported operation, a
// literal that is not a constant form) poisons its value; a poisoned value reaching a guard or
// gl_Position refuses the tape (tape_op).
// GUARDS (checked by the GPU in program order; a failing guard = "no path" = the eye keeps the
// whole draw, exact):
//   GWORD / GBOOL  a 32-bit bank / eye word read as an integer / boolean == the recorded value
//                  (every integer derived from bank bytes is fixed by the words it came from:
//                  offsets of dynamic register reads, branch / switch / select conditions);
//   GFTOI          ConvertFToS / FToU of a taped float: trunc of both interval ends == value
//                  (the a0 register: the converted integer, not the float word);
//   GFCMP          a float comparison decided by disjoint intervals: same decision;
//   GBITS          Bitcast float -> int of a taped exact float: same bits.
// Branches, switches and selects then need no guard of their own: their conditions are integers.
// Arithmetic ops (ADD SUB MUL DIV NEG SQRT RSQRT FLOOR ABS MIN MAX CLAMP) check at run time
// what the slice checks (MUL: one factor constant; DIV: constant divisor away from 0; ...):
// failing = no path. After recording: dead ops dropped, operands that are leaves are fetched
// in place (no op, no register), linear-scan registers (kNdGcTapeRegs), length limit
// (gta4_quest_nd_gcull_tape_max, 256 ops incl. guards and the four outputs).
//
// FORMAT (uint32 words; the GPU reads it from the tape arena):
//   path: [0] ops, [1] literals, [2] VS bank bytes needed | PS bank bytes << 16,
//         [3] shared bank bytes needed | registers << 16, then 2 words per op, then 3 floats per
//         literal (c, m, e of a constant form).
//   op word 0: code | dst / aux << 8 | operand a << 16; word 1: operand b | operand c << 16, or
//         the guard's 32-bit value (GWORD GBOOL GFTOI GBITS); GFCMP: word 1 = operand b.
//   operand (16 bits): kind << 14 | payload; kind 0 register, 1 literal, 2 bank word
//         (bank << 12 | word), 3 special (0..27 eye float, 32..35 position component).
//   set (one module): [0] paths (1..4), [1..4] word offset of each path from the set start.
//
// RUNNERS. NdTapeRunDouble replays a path in double with exactly the slice's arithmetic: on the
// recording banks, and on any banks whose guards pass, it returns bit for bit what Evaluate
// returns (host property test). NdTapeRunFloat is the fp32 mirror of nd_gc_tape.comp (bit for
// bit on the PC GPU): forms (c, m, e) in fp32 with the GPU error model of —
//   2^-21 instead of 2^-22 per add / mul (VS rounding and our own), 2^-19 per division / root,
//   2^-120 absolute per operation, every new m and e times (1 + 2^-20) (our rounding of the
//   bound itself), Newton reciprocals / roots (nd_gcull_types.h) inflated by 2^-18 inside bounds,
//   literals rounded to float with the rounding added to e (rounded up);
// and writes NdGcXform: c and W = (4 e + (2^-18 + 2^-21) m) (1 + 2^-20) (+ 2^-100 per unit of P on
// k < 4, for p-coefficients that underflowed in fp32). For a vertex p the GPU clip value lies in
// c. (p, 1) +- (W_j0..3. P + W_j4), P = max |p_k|, with the E8 pad (4 e + 2^-18 m) included.
// Header only, no Vulkan.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <vector>

#include "nd_gcull_types.h"
#include "nd_vs_slice.h"

namespace quest_nd {

enum NdTapeOpCode : uint8_t {
  kNdTAdd = 0, kNdTSub, kNdTMul, kNdTDiv, kNdTNeg, kNdTSqrt, kNdTRsqrt, kNdTFloor, kNdTAbs,
  kNdTMin, kNdTMax, kNdTClamp,
  kNdTOut = 16,
  kNdTGWord = 32, kNdTGBool, kNdTGFToI, kNdTGFCmp, kNdTGBits,
};
static_assert(int(kNdTAdd) == int(NdSliceTapeSink::kAdd) && int(kNdTClamp) == int(NdSliceTapeSink::kClamp) &&
                  int(kNdTDiv) == int(NdSliceTapeSink::kDiv) && int(kNdTFloor) == int(NdSliceTapeSink::kFloor),
              "tape op codes = sink op codes");
constexpr uint32_t kNdTOpReg = 0u, kNdTOpLit = 1u << 14, kNdTOpBank = 2u << 14, kNdTOpSpecial = 3u << 14;
constexpr uint32_t kNdTSpecialPos = 32;  // special payload 32..35: position component
constexpr uint32_t kNdTapeHeaderWords = 4;
constexpr uint32_t kNdTapeSetHeaderWords = 1 + kNdGcTapeMaxPaths;

enum NdTapeRefuse : uint8_t {
  kNdTapeOk = 0, kNdTapeEval, kNdTapeOp, kNdTapeLen, kNdTapeRegs, kNdTapeLits, kNdTapeBank,
  kNdTapeOut, kNdTapeRefuseCount
};
inline const char* NdTapeRefuseName(uint8_t r) {
  static const char* const kNames[] = {"ok", "eval", "tape_op", "tape_len", "tape_regs",
                                       "tape_lits", "tape_bank", "tape_out"};
  return r < kNdTapeRefuseCount ? kNames[r] : "?";
}

struct NdSliceTape {
  uint8_t refuse = kNdTapeEval;
  std::vector<uint32_t> words;  // the GPU path (format above)
  std::vector<double> lit_d;    // literals in double, 3 per literal (c, m, e): NdTapeRunDouble
  uint32_t ops = 0, lits = 0, regs = 0, guards = 0, recorded = 0;  // recorded: nodes before DCE
  uint32_t bank_need[3] = {0, 0, 0};                               // bytes
};

// ============================================================================
// Recorder.
class NdSliceTapeRecorder final : public NdSliceTapeSink {
 public:
  static constexpr uint32_t kPoison = 0xFFFFFFFFu;
  enum : uint32_t { kKindNode = 1, kKindBank = 2, kKindEye = 3, kKindPos = 4, kKindLit = 5 };
  static uint32_t Ref(uint32_t kind, uint32_t payload) { return kind << 24 | payload; }
  static uint32_t Kind(uint32_t ref) { return ref >> 24; }
  static uint32_t Payload(uint32_t ref) { return ref & 0xFFFFFFu; }

  uint8_t refuse() const { return refuse_; }

  uint32_t BankFloat(uint8_t bank, int64_t off) override {
    if (bank > 2 || off < 0 || (off & 3) || off / 4 >= 4096) return kPoison;
    Need(bank, off + 4);
    return Ref(kKindBank, uint32_t(bank) << 12 | uint32_t(off / 4));
  }
  uint32_t EyeFloat(uint32_t index) override { return index < kNdGcEyeFloats ? Ref(kKindEye, index) : kPoison; }
  uint32_t Position(uint32_t component) override { return component < 4 ? Ref(kKindPos, component) : kPoison; }
  uint32_t Float(uint8_t op, uint32_t n, const NdSliceTapeArg* args, const NdAff&) override {
    if (op >= NdSliceTapeSink::kOpCount || n == 0 || n > 3) return kPoison;
    uint32_t refs[3] = {0, 0, 0};
    for (uint32_t i = 0; i < n; ++i) {
      refs[i] = Arg(args[i]);
      if (refs[i] == kPoison) return kPoison;
    }
    Node node;
    node.op = op;
    node.a = refs[0];
    node.b = refs[1];
    node.c = refs[2];
    nodes_.push_back(node);
    return Ref(kKindNode, uint32_t(nodes_.size() - 1));
  }
  void GuardWord(uint8_t bank, int64_t off, uint32_t value, bool as_bool) override {
    uint32_t loc;
    if (off < 0 || (off & 3)) return Fail(kNdTapeBank);
    if (bank == 3) {
      if (off < 64 || off + 4 > 176) return Fail(kNdTapeBank);
      loc = Ref(kKindEye, uint32_t((off - 64) / 4));
    } else {
      if (bank > 2 || off / 4 >= 4096) return Fail(kNdTapeBank);
      Need(bank, off + 4);
      loc = Ref(kKindBank, uint32_t(bank) << 12 | uint32_t(off / 4));
    }
    const uint64_t key = uint64_t(loc) << 1 | (as_bool ? 1u : 0u);
    if (!guard_seen_.emplace(key, value).second) return;  // the same bytes: the same value
    Node node;
    node.op = as_bool ? kNdTGBool : kNdTGWord;
    node.a = loc;
    node.imm = value;
    nodes_.push_back(node);
  }
  void GuardFToI(NdSliceTapeArg x, bool is_signed, uint32_t width, uint64_t value) override {
    const uint32_t a = Arg(x);
    const int64_t sv = int64_t(int32_t(uint32_t(value)));
    if (a == kPoison || width != 32 || sv >= (1 << 24) || sv <= -(1 << 24)) return Fail(kNdTapeOp);
    // ConvertFToU of a value whose truncation is negative is undefined on the GPU (the slice reads
    // it as the wrapped integer): no tape. A recorded value >= 0 then never matches a negative
    // truncation at run time (trunc in (-1, 0) is -0 == 0, which the GPU converts exactly).
    if (!is_signed && sv < 0) return Fail(kNdTapeOp);
    Node node;
    node.op = kNdTGFToI;
    node.aux = is_signed ? 1 : 0;
    node.a = a;
    node.imm = uint32_t(value);
    nodes_.push_back(node);
  }
  void GuardFCmp(uint32_t spv_op, NdSliceTapeArg x, NdSliceTapeArg y, bool result) override {
    const uint32_t a = Arg(x), b = Arg(y);
    if (a == kPoison || b == kPoison || spv_op < 180 || spv_op > 191) return Fail(kNdTapeOp);
    Node node;
    node.op = kNdTGFCmp;
    node.aux = uint8_t((spv_op - 180) / 2 | (result ? 8u : 0u));
    node.a = a;
    node.b = b;
    nodes_.push_back(node);
  }
  void GuardBits(NdSliceTapeArg x, uint32_t bits) override {
    const uint32_t a = Arg(x);
    if (a == kPoison) return Fail(kNdTapeOp);
    Node node;
    node.op = kNdTGBits;
    node.a = a;
    node.imm = bits;
    nodes_.push_back(node);
  }
  void Output(uint32_t component, NdSliceTapeArg x) override {
    if (component >= 4) return;
    const uint32_t a = Arg(x);
    if (a == kPoison) return Fail(kNdTapeOp);
    outs_[component] = a;
    out_set_ |= 1u << component;
  }

  // After a successful Evaluate: dead ops, registers, encoding. False: out->refuse says why.
  bool Finish(NdSliceTape* out, uint32_t max_ops = 256) const;

 private:
  struct Node {
    uint8_t op = 0, aux = 0;
    uint32_t a = 0, b = 0, c = 0;  // refs (0: none)
    uint32_t imm = 0;
  };
  static bool IsGuard(uint8_t op) { return op >= kNdTGWord; }
  void Fail(uint8_t why) {
    if (!refuse_) refuse_ = why;
  }
  void Need(uint8_t bank, int64_t end) {
    if (bank <= 2) bank_need_[bank] = std::max<uint32_t>(bank_need_[bank], uint32_t(end));
  }
  // A literal argument: a constant form, pooled by its bits.
  uint32_t Arg(const NdSliceTapeArg& a) {
    if (a.tape == kPoison) return kPoison;
    if (a.tape) return a.tape;
    if (!a.f) return kPoison;
    for (int k = 0; k < 4; ++k)
      if (a.f->c[k] != 0.0 || a.f->m[k] != 0.0 || a.f->e[k] != 0.0) {
        Fail(kNdTapeOp);
        return kPoison;
      }
    uint64_t bits[3];
    std::memcpy(&bits[0], &a.f->c[4], 8);
    std::memcpy(&bits[1], &a.f->m[4], 8);
    std::memcpy(&bits[2], &a.f->e[4], 8);
    const uint64_t key = bits[0] * 0x9E3779B97F4A7C15ull ^ bits[1] * 0xC2B2AE3D27D4EB4Full ^ bits[2];
    auto range = lit_index_.equal_range(key);
    for (auto it = range.first; it != range.second; ++it) {
      const size_t i = it->second;
      if (std::memcmp(&lits_[i * 3], &a.f->c[4], 8) == 0 && std::memcmp(&lits_[i * 3 + 1], &a.f->m[4], 8) == 0 &&
          std::memcmp(&lits_[i * 3 + 2], &a.f->e[4], 8) == 0)
        return Ref(kKindLit, uint32_t(i));
    }
    const uint32_t i = uint32_t(lits_.size() / 3);
    lits_.push_back(a.f->c[4]);
    lits_.push_back(a.f->m[4]);
    lits_.push_back(a.f->e[4]);
    lit_index_.emplace(key, i);
    return Ref(kKindLit, uint32_t(i));
  }

  std::vector<Node> nodes_;
  std::vector<double> lits_;
  std::unordered_multimap<uint64_t, size_t> lit_index_;
  std::unordered_map<uint64_t, uint32_t> guard_seen_;
  uint32_t outs_[4] = {0, 0, 0, 0};
  uint32_t out_set_ = 0;
  uint32_t bank_need_[3] = {0, 0, 0};
  uint8_t refuse_ = kNdTapeOk;
};

// A literal (c, m, e in double) as the fp32 constant form the GPU uses: c rounded to float, the
// rounding (and 2^-48 |c| for the double evaluation itself) added to e, e rounded up.
// Denormals: a denormal c becomes 0 with |c| in e, a non-zero e is at least 2^-120 (a device
// that flushes reads neither as written).
inline bool NdTapeLiteralToFloat(double c, double e, float out[3]) {
  if (!std::isfinite(c) || !std::isfinite(e) || std::fabs(c) > 1e30 || e > 1e30) return false;
  float cf = float(c);
  if (nd_gcf::Denormal(cf)) cf = 0.0f;
  const double et = e + std::fabs(c - double(cf)) + std::fabs(c) * (1.0 / 281474976710656.0);
  float ef = float(et);
  while (double(ef) < et) ef = std::nextafter(ef, 3.0e38f);
  if (ef > 0.0f && ef < nd_gcf::kTiny) ef = nd_gcf::kTiny;
  out[0] = cf;
  out[1] = std::fabs(cf);
  out[2] = ef;
  return nd_gcf::Ok(cf) && nd_gcf::Ok(ef);
}

inline bool NdSliceTapeRecorder::Finish(NdSliceTape* out, uint32_t max_ops) const {
  *out = NdSliceTape{};
  out->recorded = uint32_t(nodes_.size());
  const auto fail = [&](uint8_t why) {
    out->refuse = why;
    out->words.clear();
    out->lit_d.clear();
    return false;
  };
  if (refuse_) return fail(refuse_);
  if (out_set_ != 15) return fail(kNdTapeOut);
  const size_t n = nodes_.size();
  std::vector<uint8_t> needed(n, 0);
  const auto mark = [&](uint32_t ref) {
    if (Kind(ref) == kKindNode && Payload(ref) < n) needed[Payload(ref)] = 1;
  };
  for (uint32_t j = 0; j < 4; ++j) mark(outs_[j]);
  for (size_t i = n; i-- > 0;) {
    if (IsGuard(nodes_[i].op)) needed[i] = 1;
    if (!needed[i]) continue;
    mark(nodes_[i].a);
    mark(nodes_[i].b);
    mark(nodes_[i].c);
  }
  // The emitted sequence: needed nodes in order, then the four outputs (index n + j).
  std::vector<uint32_t> seq;
  for (size_t i = 0; i < n; ++i)
    if (needed[i]) seq.push_back(uint32_t(i));
  for (uint32_t j = 0; j < 4; ++j) seq.push_back(uint32_t(n + j));
  if (seq.size() > max_ops) return fail(kNdTapeLen);
  const auto operands = [&](uint32_t s, uint32_t refs[3]) {
    if (s >= n) {
      refs[0] = outs_[s - n];
      refs[1] = refs[2] = 0;
    } else {
      refs[0] = nodes_[s].a;
      refs[1] = nodes_[s].b;
      refs[2] = nodes_[s].c;
    }
  };
  // Last use of every value node, literal renumbering.
  std::vector<uint32_t> last_use(n, UINT32_MAX);
  std::unordered_map<uint32_t, uint32_t> lit_map;
  std::vector<uint32_t> lit_order;
  for (uint32_t k = 0; k < seq.size(); ++k) {
    uint32_t refs[3];
    operands(seq[k], refs);
    for (uint32_t r : refs) {
      if (Kind(r) == kKindNode) last_use[Payload(r)] = k;
      if (Kind(r) == kKindLit && lit_map.emplace(Payload(r), uint32_t(lit_order.size())).second)
        lit_order.push_back(Payload(r));
    }
  }
  if (lit_order.size() >= (1u << 14)) return fail(kNdTapeLits);
  // Registers (linear scan; operands are read before the destination is written).
  std::vector<int32_t> reg_of(n, -1);
  bool busy[kNdGcTapeRegs] = {};
  uint32_t regs = 0;
  const auto encode = [&](uint32_t ref) -> uint32_t {
    switch (Kind(ref)) {
      case kKindNode: return kNdTOpReg | uint32_t(reg_of[Payload(ref)]);
      case kKindLit: return kNdTOpLit | lit_map[Payload(ref)];
      case kKindBank: return kNdTOpBank | Payload(ref);
      case kKindEye: return kNdTOpSpecial | Payload(ref);
      case kKindPos: return kNdTOpSpecial | (kNdTSpecialPos + Payload(ref));
      default: return 0;
    }
  };
  std::vector<uint32_t>& w = out->words;
  w.assign(kNdTapeHeaderWords, 0);
  for (uint32_t k = 0; k < seq.size(); ++k) {
    const uint32_t s = seq[k];
    uint32_t refs[3];
    operands(s, refs);
    uint32_t enc[3] = {0, 0, 0};
    for (int i = 0; i < 3; ++i) {
      if (!refs[i]) continue;
      if (Kind(refs[i]) == kKindNode && reg_of[Payload(refs[i])] < 0) return fail(kNdTapeOp);
      enc[i] = encode(refs[i]);
    }
    for (int i = 0; i < 3; ++i)
      if (refs[i] && Kind(refs[i]) == kKindNode && last_use[Payload(refs[i])] == k)
        busy[reg_of[Payload(refs[i])]] = false;
    uint32_t w0 = 0, w1 = 0;
    if (s >= n) {  // output
      w0 = kNdTOut | uint32_t(s - n) << 8 | enc[0] << 16;
    } else {
      const Node& node = nodes_[s];
      if (IsGuard(node.op)) {
        ++out->guards;
        w0 = node.op | uint32_t(node.aux) << 8 | enc[0] << 16;
        w1 = node.op == kNdTGFCmp ? enc[1] : node.imm;
      } else {
        uint32_t r = 0;
        while (r < kNdGcTapeRegs && busy[r]) ++r;
        if (r == kNdGcTapeRegs) return fail(kNdTapeRegs);
        busy[r] = true;
        reg_of[s] = int32_t(r);
        regs = std::max(regs, r + 1);
        if (last_use[s] == UINT32_MAX) busy[r] = false;  // never read (cannot happen after DCE)
        w0 = node.op | r << 8 | enc[0] << 16;
        w1 = enc[1] | enc[2] << 16;
      }
    }
    w.push_back(w0);
    w.push_back(w1);
  }
  for (uint32_t i : lit_order) {
    float f[3];
    if (!NdTapeLiteralToFloat(lits_[i * 3], lits_[i * 3 + 2], f)) return fail(kNdTapeLits);
    for (int k = 0; k < 3; ++k) w.push_back(nd_gcf::Bits(f[k]));
    out->lit_d.push_back(lits_[i * 3]);
    out->lit_d.push_back(lits_[i * 3 + 1]);
    out->lit_d.push_back(lits_[i * 3 + 2]);
  }
  for (int b = 0; b < 3; ++b) {
    out->bank_need[b] = bank_need_[b];
    if (bank_need_[b] > 0xFFFFu) return fail(kNdTapeBank);
  }
  out->ops = uint32_t(seq.size());
  out->lits = uint32_t(lit_order.size());
  out->regs = regs;
  w[0] = out->ops;
  w[1] = out->lits;
  w[2] = bank_need_[0] | bank_need_[1] << 16;
  w[3] = bank_need_[2] | regs << 16;
  out->refuse = kNdTapeOk;
  return true;
}

// Record one evaluation of `slice` on `banks` (one eye) into `tape`. aff: Evaluate's result.
inline bool NdSliceTapeRecord(NdVsSlice& slice, const NdSliceBanks& banks, NdSliceTape* tape,
                              NdAff aff[4], uint32_t max_ops = 256, uint8_t* eval_why = nullptr) {
  NdSliceTapeRecorder recorder;
  uint8_t why = 0;
  if (!slice.Evaluate(banks, aff, &why, &recorder)) {
    if (eval_why) *eval_why = why;
    *tape = NdSliceTape{};
    tape->refuse = kNdTapeEval;
    return false;
  }
  if (eval_why) *eval_why = why;
  return recorder.Finish(tape, max_ops);
}

// One module's paths (1..4) as the set the GPU reads at entry.tape_offset.
inline std::vector<uint32_t> NdTapeSetEncode(const NdSliceTape* const* paths, uint32_t count) {
  std::vector<uint32_t> w(kNdTapeSetHeaderWords, 0);
  count = std::min(count, kNdGcTapeMaxPaths);
  w[0] = count;
  for (uint32_t i = 0; i < count; ++i) {
    w[1 + i] = uint32_t(w.size());
    w.insert(w.end(), paths[i]->words.begin(), paths[i]->words.end());
  }
  return w;
}

// ============================================================================
// Double runner: the slice's own arithmetic (nd_vs_slice.h Add / Mul / Div / ConstUnary).
namespace nd_tape_detail {
constexpr double kU = 1.0 / 4194304.0;
constexpr double kUDiv = 1.0 / 1048576.0;
constexpr double kTiny = 7.52316384526264e-37;
inline bool IsConst(const NdAff& f) {
  for (int k = 0; k < 4; ++k)
    if (f.c[k] != 0.0 || f.m[k] != 0.0 || f.e[k] != 0.0) return false;
  return true;
}
inline bool Finite(const NdAff& r) {
  for (int k = 0; k < 5; ++k)
    if (!std::isfinite(r.c[k]) || !std::isfinite(r.m[k]) || !std::isfinite(r.e[k]) || r.m[k] > 1e30 ||
        r.e[k] > 1e30)
      return false;
  return true;
}
inline bool Const(double v, NdAff& r) {
  if (!std::isfinite(v)) return false;
  for (int k = 0; k < 5; ++k) r.c[k] = r.m[k] = r.e[k] = 0.0;
  r.c[4] = v;
  r.m[4] = std::fabs(v);
  return true;
}
inline bool Add(const NdAff& a, const NdAff& b, double sign, NdAff& r) {
  for (int k = 0; k < 5; ++k) {
    r.c[k] = a.c[k] + sign * b.c[k];
    r.m[k] = a.m[k] + b.m[k];
    r.e[k] = a.e[k] + b.e[k] + kU * (a.m[k] + b.m[k] + a.e[k] + b.e[k]);
  }
  r.e[4] += kTiny;
  if (IsConst(r)) r.m[4] = std::fabs(r.c[4]);
  return Finite(r);
}
inline bool Mul(const NdAff& a, const NdAff& b, NdAff& r) {
  const bool ca = IsConst(a), cb = IsConst(b);
  if (!ca && !cb) return false;
  const NdAff& k = ca ? a : b;
  const NdAff& x = ca ? b : a;
  const double kv = k.c[4], ke = k.e[4], ka = std::fabs(kv);
  for (int i = 0; i < 5; ++i) {
    r.c[i] = kv * x.c[i];
    r.m[i] = ka * x.m[i];
    r.e[i] = ka * x.e[i] + ke * (x.m[i] + x.e[i]) + kU * (ka + ke) * (x.m[i] + x.e[i]);
  }
  r.e[4] += kTiny;
  if (IsConst(r)) r.m[4] = std::fabs(r.c[4]);
  return Finite(r);
}
inline bool Div(const NdAff& a, const NdAff& b, NdAff& r) {
  if (!IsConst(b)) return false;
  const double kv = b.c[4], ke = b.e[4], ka = std::fabs(kv);
  if (!(ka > 2.0 * ke) || ka == 0.0) return false;
  const double low = ka - ke;
  for (int i = 0; i < 5; ++i) {
    const double mag = a.m[i] + a.e[i];
    r.c[i] = a.c[i] / kv;
    r.m[i] = a.m[i] / ka;
    r.e[i] = a.e[i] / low + mag * ke / (ka * low) + kUDiv * mag / low;
  }
  r.e[4] += kTiny;
  if (IsConst(r)) r.m[4] = std::fabs(r.c[4]);
  return Finite(r);
}
inline bool ConstUnary(double fv, double slope, double e, double rel, NdAff& r) {
  if (!Const(fv, r)) return false;
  r.e[4] = slope * e + rel * std::fabs(fv) + kTiny;
  r.m[4] = std::fabs(fv);
  return Finite(r);
}
}  // namespace nd_tape_detail

// Replays `tape` on banks (the eye block in banks.eye_block). False: no path (a guard or a
// run-time check failed). fail_op: the op index that failed.
inline bool NdTapeRunDouble(const NdSliceTape& tape, const NdSliceBanks& banks, NdAff out[4],
                            uint32_t* fail_op = nullptr) {
  using namespace nd_tape_detail;
  if (tape.refuse != kNdTapeOk || tape.words.size() < kNdTapeHeaderWords) return false;
  const uint32_t* w = tape.words.data();
  const uint32_t ops = w[0];
  NdAff regs[kNdGcTapeRegs];
  const auto read32 = [&](uint32_t bank, uint32_t word, uint32_t& v) {
    const uint64_t o = uint64_t(word) * 4;
    if (bank > 2 || !banks.bank[bank] || o + 4 > banks.bank_size[bank]) return false;
    std::memcpy(&v, banks.bank[bank] + o, 4);
    return true;
  };
  const auto read_loc = [&](uint32_t operand, uint32_t& v) {  // a raw 32-bit word
    if ((operand & 0xC000u) == kNdTOpBank) return read32((operand >> 12) & 3u, operand & 0xFFFu, v);
    if ((operand & 0xC000u) == kNdTOpSpecial && (operand & 0x3FFFu) < kNdGcEyeFloats && banks.eye_block) {
      std::memcpy(&v, &banks.eye_block[operand & 0x3FFFu], 4);
      return true;
    }
    return false;
  };
  const auto fetch = [&](uint32_t operand, NdAff& f) -> bool {
    const uint32_t kind = operand & 0xC000u, p = operand & 0x3FFFu;
    switch (kind) {
      case kNdTOpReg:
        if (p >= kNdGcTapeRegs) return false;
        f = regs[p];
        return true;
      case kNdTOpLit:
        if (p * 3 + 2 >= tape.lit_d.size()) return false;
        for (int k = 0; k < 5; ++k) f.c[k] = f.m[k] = f.e[k] = 0.0;
        f.c[4] = tape.lit_d[p * 3];
        f.m[4] = tape.lit_d[p * 3 + 1];
        f.e[4] = tape.lit_d[p * 3 + 2];
        return true;
      case kNdTOpBank: {
        uint32_t v;
        if (!read32(p >> 12, p & 0xFFFu, v)) return false;
        float x;
        std::memcpy(&x, &v, 4);
        return Const(double(x), f);
      }
      default:
        if (p < kNdGcEyeFloats) return banks.eye_block && Const(double(banks.eye_block[p]), f);
        if (p >= kNdTSpecialPos && p < kNdTSpecialPos + 4) {
          for (int k = 0; k < 5; ++k) f.c[k] = f.m[k] = f.e[k] = 0.0;
          f.c[p - kNdTSpecialPos] = 1.0;
          f.m[p - kNdTSpecialPos] = 1.0;
          return true;
        }
        return false;
    }
  };
  uint32_t outs = 0;
  for (uint32_t i = 0; i < ops; ++i) {
    const uint32_t w0 = w[kNdTapeHeaderWords + 2 * i], w1 = w[kNdTapeHeaderWords + 2 * i + 1];
    const uint32_t op = w0 & 0xFFu, dst = (w0 >> 8) & 0xFFu, a = w0 >> 16, b = w1 & 0xFFFFu, c = w1 >> 16;
    bool ok = true;
    NdAff x{}, y{}, z{}, r{};
    switch (op) {
      case kNdTAdd: case kNdTSub:
        ok = fetch(a, x) && fetch(b, y) && Add(x, y, op == kNdTAdd ? 1.0 : -1.0, r);
        break;
      case kNdTMul: ok = fetch(a, x) && fetch(b, y) && Mul(x, y, r); break;
      case kNdTDiv: ok = fetch(a, x) && fetch(b, y) && Div(x, y, r); break;
      case kNdTNeg:
        ok = fetch(a, x);
        r = x;
        for (int k = 0; k < 5; ++k) r.c[k] = -r.c[k];
        break;
      case kNdTSqrt: case kNdTRsqrt: case kNdTFloor: case kNdTAbs: {
        ok = fetch(a, x) && IsConst(x);
        if (!ok) break;
        const double v = x.c[4], e = x.e[4];
        if (op == kNdTSqrt)
          ok = v - e > 0 && ConstUnary(std::sqrt(v), 0.5 / std::sqrt(v - e), e, kUDiv, r);
        else if (op == kNdTRsqrt)
          ok = v - e > 0 && ConstUnary(1.0 / std::sqrt(v), 0.5 * std::pow(v - e, -1.5), e, kUDiv, r);
        else if (op == kNdTFloor)
          ok = std::floor(v - e) == std::floor(v + e) && Const(std::floor(v), r);
        else
          ok = ConstUnary(std::fabs(v), 1.0, e, 0.0, r);
        break;
      }
      case kNdTMin: case kNdTMax: {
        ok = fetch(a, x) && fetch(b, y) && IsConst(x) && IsConst(y);
        if (!ok) break;
        const double v = op == kNdTMax ? std::max(x.c[4], y.c[4]) : std::min(x.c[4], y.c[4]);
        ok = ConstUnary(v, 1.0, std::max(x.e[4], y.e[4]), 0.0, r);
        break;
      }
      case kNdTClamp: {
        ok = fetch(a, x) && fetch(b, y) && fetch(c, z) && IsConst(x) && IsConst(y) && IsConst(z);
        if (!ok) break;
        const double v = std::min(std::max(x.c[4], y.c[4]), z.c[4]);
        ok = ConstUnary(v, 1.0, std::max({x.e[4], y.e[4], z.e[4]}), 0.0, r);
        break;
      }
      case kNdTOut:
        ok = dst < 4 && fetch(a, out[dst]);
        outs |= ok ? 1u << dst : 0u;
        break;
      case kNdTGWord: case kNdTGBool: {
        uint32_t v;
        ok = read_loc(a, v) && (op == kNdTGWord ? v == w1 : uint32_t(v != 0) == w1);
        break;
      }
      case kNdTGFToI: {
        ok = fetch(a, x) && IsConst(x);
        if (!ok) break;
        const double lo = std::trunc(x.c[4] - x.e[4]), hi = std::trunc(x.c[4] + x.e[4]);
        ok = lo == hi && std::fabs(lo) <= 9.0e15 && uint32_t(uint64_t(int64_t(lo))) == w1;
        break;
      }
      case kNdTGFCmp: {
        ok = fetch(a, x) && fetch(w1 & 0xFFFFu, y) && IsConst(x) && IsConst(y);
        if (!ok) break;
        const double xl = x.c[4] - x.e[4], xh = x.c[4] + x.e[4], yl = y.c[4] - y.e[4], yh = y.c[4] + y.e[4];
        int res = -1;
        switch (dst & 7u) {
          case 0: res = (xl == xh && yl == yh) ? int(xl == yl) : (xh < yl || yh < xl) ? 0 : -1; break;
          case 1: res = (xl == xh && yl == yh) ? int(xl != yl) : (xh < yl || yh < xl) ? 1 : -1; break;
          case 2: res = xh < yl ? 1 : xl >= yh ? 0 : -1; break;
          case 3: res = xl > yh ? 1 : xh <= yl ? 0 : -1; break;
          case 4: res = xh <= yl ? 1 : xl > yh ? 0 : -1; break;
          default: res = xl >= yh ? 1 : xh < yl ? 0 : -1; break;
        }
        ok = res >= 0 && res == int((dst >> 3) & 1u);
        break;
      }
      case kNdTGBits: {
        ok = fetch(a, x) && IsConst(x) && x.e[4] == 0.0;
        if (!ok) break;
        const float f = float(x.c[4]);
        uint32_t bits;
        std::memcpy(&bits, &f, 4);
        ok = double(f) == x.c[4] && bits == w1;
        break;
      }
      default:
        ok = false;
        break;
    }
    if (ok && op < kNdTOut) {
      if (dst >= kNdGcTapeRegs) ok = false;
      else regs[dst] = r;
    }
    if (!ok) {
      if (fail_op) *fail_op = i;
      return false;
    }
  }
  return outs == 15;
}

// ============================================================================
// fp32 mirror of geom/nd_gc_tape.comp (nd_gc_common.glsl NdTape*), bit for bit.
struct NdAffF {
  float c[5], m[5], e[5];
};
struct NdTapeFloatSrc {
  const uint8_t* bank[3] = {nullptr, nullptr, nullptr};  // GPU bytes (host byte order)
  uint32_t size[3] = {0, 0, 0};
  const float* eye = nullptr;  // 28 floats
};

namespace nd_tape_f {
using namespace nd_gcf;
inline void Zero(NdAffF& f) {
  for (int k = 0; k < 5; ++k) f.c[k] = f.m[k] = f.e[k] = 0.0f;
}
inline bool IsConst(const NdAffF& f) {
  for (int k = 0; k < 4; ++k)
    if (f.c[k] != 0.0f || f.m[k] != 0.0f || f.e[k] != 0.0f) return false;
  return true;
}
inline bool FormOk(const NdAffF& f) {
  for (int k = 0; k < 5; ++k)
    if (!Ok(f.c[k]) || !Ok(f.m[k]) || !Ok(f.e[k])) return false;
  return true;
}
// A bank / eye float. Denormal bits: 0 +- 2^-120 (the VS may read the value or 0).
inline bool Const(float v, NdAffF& r) {
  Zero(r);
  if (Denormal(v)) {
    r.e[4] = kTiny;
    return true;
  }
  r.c[4] = v;
  r.m[4] = Abs(v);
  return Ok(v);
}
// Every op charges 2^-120 on each component that can be non-zero (k < 4 too): a result the device
// flushes to 0 loses less than that. A component that is exactly 0 stays 0.
inline bool Add(const NdAffF& a, const NdAffF& b, bool sub, NdAffF& r) {
  for (int k = 0; k < 5; ++k) {
    r.c[k] = sub ? a.c[k] - b.c[k] : a.c[k] + b.c[k];
    const float m = a.m[k] + b.m[k];
    r.m[k] = m * kUp;
    const float mag = (m + a.e[k]) + b.e[k];
    float e = (a.e[k] + b.e[k]) + kU21 * mag;
    if (k == 4 || mag != 0.0f) e = e + kTiny;
    r.e[k] = e * kUp;
  }
  if (IsConst(r)) r.m[4] = Abs(r.c[4]);
  return FormOk(r);
}
inline bool Mul(const NdAffF& a, const NdAffF& b, NdAffF& r) {
  const bool ca = IsConst(a), cb = IsConst(b);
  if (!ca && !cb) return false;
  const NdAffF& k = ca ? a : b;
  const NdAffF& x = ca ? b : a;
  const float kv = k.c[4], ke = k.e[4], ka = Abs(kv);
  const float kk = ka + ke;
  for (int i = 0; i < 5; ++i) {
    r.c[i] = kv * x.c[i];
    r.m[i] = (ka * x.m[i]) * kUp;
    const float mag = x.m[i] + x.e[i];
    float e = (ka * x.e[i] + ke * mag) + kU21 * (kk * mag);
    if (i == 4 || (kk != 0.0f && mag != 0.0f)) e = e + kTiny;
    r.e[i] = e * kUp;
  }
  if (IsConst(r)) r.m[4] = Abs(r.c[4]);
  return FormOk(r);
}
inline bool Div(const NdAffF& a, const NdAffF& b, NdAffF& r) {
  if (!IsConst(b)) return false;
  const float kv = b.c[4], ke = b.e[4], ka = Abs(kv);
  if (!(ka > 2.0f * ke) || !Domain(ka)) return false;
  const float low = (ka - ke) * kDown22;
  if (!Domain(low)) return false;
  const float inv = Rcp(kv);
  const float rka = Rcp(ka) * kUp18;
  const float rlow = Rcp(low) * kUp18;
  const float kr = rka * rlow;
  for (int i = 0; i < 5; ++i) {
    const float mag = a.m[i] + a.e[i];
    r.c[i] = a.c[i] * inv;
    r.m[i] = (a.m[i] * rka) * kUp;
    float e = (a.e[i] * rlow + (mag * ke) * kr) + kU19 * (mag * rlow);
    if (i == 4 || mag != 0.0f) e = e + kTiny;
    r.e[i] = e * kUp;
  }
  if (IsConst(r)) r.m[4] = Abs(r.c[4]);
  return FormOk(r);
}
// A constant result fv with |error| <= slope e + rel |fv| + 2^-120 (rounded up).
inline bool ConstUnary(float fv, float slope, float e, float rel, NdAffF& r) {
  Zero(r);
  r.c[4] = fv;
  r.m[4] = Abs(fv);
  const float err = (slope * e + rel * Abs(fv)) + kTiny;
  r.e[4] = err * kUp;
  return FormOk(r);
}
}  // namespace nd_tape_f

// The T pass for one path: false = no path. out: c and W (format of NdGcXform).
inline bool NdTapeRunFloat(const uint32_t* path, uint32_t path_words, const NdTapeFloatSrc& src,
                           NdGcXform* out) {
  using namespace nd_tape_f;
  if (!path || path_words < kNdTapeHeaderWords) return false;
  const uint32_t ops = path[0], lits = path[1];
  if (kNdTapeHeaderWords + 2 * ops + 3 * lits > path_words) return false;
  const uint32_t* lit = path + kNdTapeHeaderWords + 2 * ops;
  NdAffF regs[kNdGcTapeRegs];
  for (auto& r : regs) Zero(r);
  const auto read32 = [&](uint32_t bank, uint32_t word, uint32_t& v) {
    const uint32_t o = word * 4u;
    if (bank > 2 || !src.bank[bank] || o + 4u > src.size[bank]) return false;
    std::memcpy(&v, src.bank[bank] + o, 4);
    return true;
  };
  const auto read_loc = [&](uint32_t operand, uint32_t& v) {
    if ((operand & 0xC000u) == kNdTOpBank) return read32((operand >> 12) & 3u, operand & 0xFFFu, v);
    if ((operand & 0xC000u) == kNdTOpSpecial && (operand & 0x3FFFu) < kNdGcEyeFloats && src.eye) {
      v = Bits(src.eye[operand & 0x3FFFu]);
      return true;
    }
    return false;
  };
  const auto fetch = [&](uint32_t operand, NdAffF& f) -> bool {
    const uint32_t kind = operand & 0xC000u, p = operand & 0x3FFFu;
    if (kind == kNdTOpReg) {
      if (p >= kNdGcTapeRegs) return false;
      f = regs[p];
      return true;
    }
    if (kind == kNdTOpLit) {
      if (p >= lits) return false;
      Zero(f);
      f.c[4] = FromBits(lit[3 * p]);
      f.m[4] = FromBits(lit[3 * p + 1]);
      f.e[4] = FromBits(lit[3 * p + 2]);
      return true;
    }
    if (kind == kNdTOpBank) {
      uint32_t v;
      return read32(p >> 12, p & 0xFFFu, v) && Const(FromBits(v), f);
    }
    if (p < kNdGcEyeFloats) return src.eye && Const(src.eye[p], f);
    if (p >= kNdTSpecialPos && p < kNdTSpecialPos + 4) {
      Zero(f);
      f.c[p - kNdTSpecialPos] = 1.0f;
      f.m[p - kNdTSpecialPos] = 1.0f;
      return true;
    }
    return false;
  };
  uint32_t outs = 0;
  for (uint32_t i = 0; i < ops; ++i) {
    const uint32_t w0 = path[kNdTapeHeaderWords + 2 * i], w1 = path[kNdTapeHeaderWords + 2 * i + 1];
    const uint32_t op = w0 & 0xFFu, dst = (w0 >> 8) & 0xFFu, a = w0 >> 16, b = w1 & 0xFFFFu, c = w1 >> 16;
    bool ok = true;
    NdAffF x, y, z, r;
    Zero(r);
    switch (op) {
      case kNdTAdd: case kNdTSub: ok = fetch(a, x) && fetch(b, y) && Add(x, y, op == kNdTSub, r); break;
      case kNdTMul: ok = fetch(a, x) && fetch(b, y) && Mul(x, y, r); break;
      case kNdTDiv: ok = fetch(a, x) && fetch(b, y) && Div(x, y, r); break;
      case kNdTNeg:
        ok = fetch(a, x);
        r = x;
        for (int k = 0; k < 5; ++k) r.c[k] = -r.c[k];
        break;
      case kNdTSqrt: case kNdTRsqrt: case kNdTFloor: case kNdTAbs: {
        ok = fetch(a, x) && IsConst(x);
        if (!ok) break;
        const float v = x.c[4], e = x.e[4];
        if (op == kNdTAbs) {
          ok = ConstUnary(Abs(v), 1.0f, e, 0.0f, r);
          break;
        }
        const float lo = Lo(v, e), hi = Hi(v, e);
        if (op == kNdTFloor) {
          const float fl = std::floor(lo);
          ok = std::floor(hi) == fl && Const(fl, r);
          break;
        }
        ok = lo > 0.0f && Domain(lo) && Domain(v);
        if (!ok) break;
        const float rl = Rsqrt(lo) * kUp18;
        if (op == kNdTSqrt) {
          const float s = v * Rsqrt(v);
          ok = ConstUnary(s, 0.5f * rl, e, kU19, r);
        } else {
          const float slope = (((0.5f * rl) * rl) * rl) * kUp;
          ok = ConstUnary(Rsqrt(v), slope, e, kU19, r);
        }
        break;
      }
      case kNdTMin: case kNdTMax: {
        ok = fetch(a, x) && fetch(b, y) && IsConst(x) && IsConst(y);
        if (!ok) break;
        const float v = op == kNdTMax ? Max(x.c[4], y.c[4]) : Min(x.c[4], y.c[4]);
        ok = ConstUnary(v, 1.0f, Max(x.e[4], y.e[4]), 0.0f, r);
        break;
      }
      case kNdTClamp: {
        ok = fetch(a, x) && fetch(b, y) && fetch(c, z) && IsConst(x) && IsConst(y) && IsConst(z);
        if (!ok) break;
        const float v = Min(Max(x.c[4], y.c[4]), z.c[4]);
        ok = ConstUnary(v, 1.0f, Max(Max(x.e[4], y.e[4]), z.e[4]), 0.0f, r);
        break;
      }
      case kNdTOut: {
        ok = dst < 4 && fetch(a, x);
        if (!ok) break;
        for (int k = 0; k < 5; ++k) {
          out->c[dst][k] = x.c[k];
          const float wv = (4.0f * x.e[k] + 4.291534423828125e-06f * x.m[k]) * kUp;
          out->w[dst][k] = k < 4 ? wv + kPUnit : wv;
          ok = ok && Ok(out->c[dst][k]) && Ok(out->w[dst][k]);
        }
        outs |= ok ? 1u << dst : 0u;
        break;
      }
      case kNdTGWord: case kNdTGBool: {
        uint32_t v;
        ok = read_loc(a, v) && (op == kNdTGWord ? v == w1 : uint32_t(v != 0u) == w1);
        break;
      }
      case kNdTGFToI: {
        ok = fetch(a, x) && IsConst(x);
        if (!ok) break;
        const float lo = std::trunc(Lo(x.c[4], x.e[4])), hi = std::trunc(Hi(x.c[4], x.e[4]));
        ok = lo == hi && Abs(lo) < 16777216.0f && int32_t(lo) == int32_t(w1);
        break;
      }
      case kNdTGFCmp: {
        ok = fetch(a, x) && fetch(w1 & 0xFFFFu, y) && IsConst(x) && IsConst(y);
        if (!ok) break;
        const float xl = Lo(x.c[4], x.e[4]), xh = Hi(x.c[4], x.e[4]);
        const float yl = Lo(y.c[4], y.e[4]), yh = Hi(y.c[4], y.e[4]);
        int res = -1;
        switch (dst & 7u) {
          case 0: res = (xl == xh && yl == yh) ? int(xl == yl) : (xh < yl || yh < xl) ? 0 : -1; break;
          case 1: res = (xl == xh && yl == yh) ? int(xl != yl) : (xh < yl || yh < xl) ? 1 : -1; break;
          case 2: res = xh < yl ? 1 : xl >= yh ? 0 : -1; break;
          case 3: res = xl > yh ? 1 : xh <= yl ? 0 : -1; break;
          case 4: res = xh <= yl ? 1 : xl > yh ? 0 : -1; break;
          default: res = xl >= yh ? 1 : xh < yl ? 0 : -1; break;
        }
        ok = res >= 0 && res == int((dst >> 3) & 1u);
        break;
      }
      case kNdTGBits:
        ok = fetch(a, x) && IsConst(x) && x.e[4] == 0.0f && Bits(x.c[4]) == w1;
        break;
      default:
        ok = false;
        break;
    }
    if (!ok) return false;
    if (op < kNdTOut) {
      if (dst >= kNdGcTapeRegs) return false;
      regs[dst] = r;
    }
  }
  return outs == 15;
}

// A module's set (NdTapeSetEncode words): the first path that runs. Returns path + 1, 0: none.
inline uint32_t NdTapeSetRunFloat(const uint32_t* set, uint32_t set_words, const NdTapeFloatSrc& src,
                                  NdGcXform* out) {
  if (!set || set_words < kNdTapeSetHeaderWords) return 0;
  const uint32_t paths = std::min(set[0], kNdGcTapeMaxPaths);
  for (uint32_t i = 0; i < paths; ++i) {
    const uint32_t at = set[1 + i];
    if (at >= set_words) return 0;
    if (NdTapeRunFloat(set + at, set_words - at, src, out)) return i + 1;
  }
  return 0;
}

}  // namespace quest_nd
