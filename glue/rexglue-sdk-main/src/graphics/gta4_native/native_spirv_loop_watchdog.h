#pragma once
// Bounds every structured loop of a recompiled shader by a per-invocation
// iteration budget. Xenos loops use 8-bit counters, so a legitimate shader never
// comes close to the budget; a loop that does (stale constants, NaN-driven
// predicates in the control-flow state machine) ends the invocation instead of
// running until the kernel resets the GPU.
//
// Each void function gets one Function-storage counter. Every loop header
// increments it; once the budget is spent the header branches to a new block
// that returns (single-block loops, whose header is the continue target, are
// skipped). Returning (rather than leaving through the merge block) adds no
// edge to the merge, so values that flow out of the loop by dominance stay
// valid. A header ending in OpBranchConditional is split: the header tests the
// budget and a new block repeats the original conditional branch, so OpPhis in
// its targets name the new block as their predecessor.
#include <cstdint>
#include <optional>
#include <unordered_map>
#include <vector>

namespace rex::graphics::gta4_native {

struct SpirvLoopWatchdogResult {
  std::vector<uint32_t> words;
  uint32_t guarded_loops = 0;
};

inline std::optional<SpirvLoopWatchdogResult> AddSpirvLoopWatchdog(const std::vector<uint32_t>& in,
                                                                   uint32_t budget) {
  constexpr uint16_t kOpTypeVoid = 19, kOpTypeBool = 20, kOpTypeInt = 21, kOpTypePointer = 32,
                     kOpConstant = 43, kOpFunction = 54, kOpFunctionEnd = 56, kOpVariable = 59,
                     kOpLoad = 61, kOpStore = 62, kOpLabel = 248, kOpBranch = 249,
                     kOpBranchConditional = 250, kOpLoopMerge = 246, kOpReturn = 253,
                     kOpIAdd = 128, kOpULessThan = 176, kOpPhi = 245;
  constexpr uint32_t kStorageFunction = 7;
  if (in.size() < 5 || in[0] != 0x07230203u) return std::nullopt;

  uint32_t bound = in[3];
  uint32_t uint_type = 0, bool_type = 0, uint_function_pointer = 0, void_type = 0;
  size_t first_function = 0;
  struct Split {
    uint32_t header, guard;
  };
  // Blocks targeted by a split header: their OpPhis must name the guard block.
  std::unordered_map<uint32_t, Split> phi_renames;
  std::unordered_map<size_t, uint32_t> guards;  // OpLoopMerge word index -> guard label
  bool void_function = false;
  uint32_t current_label = 0;
  for (size_t i = 5; i < in.size();) {
    const uint32_t count = in[i] >> 16;
    const uint16_t op = uint16_t(in[i] & 0xFFFF);
    if (!count || i + count > in.size()) return std::nullopt;
    const uint32_t* w = in.data() + i;
    if (op == kOpTypeVoid) void_type = w[1];
    if (op == kOpTypeInt && w[2] == 32 && w[3] == 0 && !uint_type) uint_type = w[1];
    if (op == kOpTypeBool && !bool_type) bool_type = w[1];
    if (op == kOpTypePointer && w[2] == kStorageFunction && w[3] == uint_type && uint_type)
      uint_function_pointer = w[1];
    if (op == kOpFunction) {
      if (!first_function) first_function = i;
      void_function = void_type && w[1] == void_type;
    }
    if (op == kOpLabel) current_label = w[1];
    // A header that is its own continue target belongs to the continue
    // construct, where a returning block would break post-dominance.
    if (op == kOpLoopMerge && void_function && w[2] != current_label && i + count < in.size()) {
      const uint32_t* t = in.data() + i + count;
      const uint16_t t_op = uint16_t(t[0] & 0xFFFF);
      if (t_op == kOpBranch) {
        guards[i] = 0;
      } else if (t_op == kOpBranchConditional) {
        const uint32_t guard = bound++;
        guards[i] = guard;
        phi_renames[t[2]] = {current_label, guard};
        phi_renames[t[3]] = {current_label, guard};
      }
    }
    i += count;
  }
  if (guards.empty() || !first_function) return std::nullopt;

  std::vector<uint32_t> globals;
  auto emit_to = [](std::vector<uint32_t>& out, uint16_t op, std::initializer_list<uint32_t> operands) {
    out.push_back(uint32_t(operands.size() + 1) << 16 | op);
    out.insert(out.end(), operands);
  };
  if (!uint_type) {
    uint_type = bound++;
    emit_to(globals, kOpTypeInt, {uint_type, 32, 0});
  }
  if (!bool_type) {
    bool_type = bound++;
    emit_to(globals, kOpTypeBool, {bool_type});
  }
  if (!uint_function_pointer) {
    uint_function_pointer = bound++;
    emit_to(globals, kOpTypePointer, {uint_function_pointer, kStorageFunction, uint_type});
  }
  const uint32_t zero = bound++, one = bound++, limit = bound++;
  emit_to(globals, kOpConstant, {uint_type, zero, 0});
  emit_to(globals, kOpConstant, {uint_type, one, 1});
  emit_to(globals, kOpConstant, {uint_type, limit, budget});

  SpirvLoopWatchdogResult result;
  std::vector<uint32_t>& out = result.words;
  out.reserve(in.size() + in.size() / 6 + globals.size() + 64);
  out.insert(out.end(), in.begin(), in.begin() + 5);

  uint32_t counter = 0;
  bool in_function = false, first_block = false, counter_initialized = false;
  current_label = 0;
  for (size_t i = 5; i < in.size();) {
    const uint32_t count = in[i] >> 16;
    const uint16_t op = uint16_t(in[i] & 0xFFFF);
    const uint32_t* w = in.data() + i;
    if (i == first_function) out.insert(out.end(), globals.begin(), globals.end());

    if (op == kOpFunction) {
      in_function = true;
      first_block = counter_initialized = false;
      counter = 0;
    } else if (op == kOpFunctionEnd) {
      in_function = false;
    }
    // The counter joins the first block's leading OpVariables and is zeroed
    // right after them.
    if (in_function && first_block && !counter_initialized && op != kOpVariable) {
      emit_to(out, kOpStore, {counter, zero});
      counter_initialized = true;
      first_block = false;
    }

    if (op == kOpLoopMerge && counter) {
      if (const auto guard = guards.find(i); guard != guards.end()) {
        const uint32_t* t = in.data() + i + count;
        const uint32_t t_count = t[0] >> 16;
        const uint32_t value = bound++, next = bound++, ok = bound++, expired = bound++;
        emit_to(out, kOpLoad, {uint_type, value, counter});
        emit_to(out, kOpIAdd, {uint_type, next, value, one});
        emit_to(out, kOpStore, {counter, next});
        emit_to(out, kOpULessThan, {bool_type, ok, next, limit});
        out.insert(out.end(), w, w + count);
        if (guard->second) {
          emit_to(out, kOpBranchConditional, {ok, guard->second, expired});
          emit_to(out, kOpLabel, {guard->second});
          out.insert(out.end(), t, t + t_count);
        } else {
          emit_to(out, kOpBranchConditional, {ok, t[1], expired});
        }
        emit_to(out, kOpLabel, {expired});
        out.push_back(uint32_t(1) << 16 | kOpReturn);
        ++result.guarded_loops;
        i += count + t_count;
        continue;
      }
    }

    if (op == kOpLabel) current_label = w[1];
    if (op == kOpPhi) {
      if (const auto rename = phi_renames.find(current_label); rename != phi_renames.end()) {
        const size_t start = out.size();
        out.insert(out.end(), w, w + count);
        for (size_t parent = start + 4; parent < out.size(); parent += 2)
          if (out[parent] == rename->second.header) out[parent] = rename->second.guard;
        i += count;
        continue;
      }
    }
    out.insert(out.end(), w, w + count);

    if (op == kOpLabel && in_function && !counter) {
      counter = bound++;
      emit_to(out, kOpVariable, {uint_function_pointer, counter, kStorageFunction});
      first_block = true;
    }
    i += count;
  }
  if (!result.guarded_loops) return std::nullopt;
  out[3] = bound;
  return result;
}

// ---- Structured variant (WDFIX) --------------------------
// AddSpirvLoopWatchdog above makes every module it guards invalid for spirv-val ("Selection must be structured"): the
// loop header, right after its OpLoopMerge, ends in an OpBranchConditional whose two targets (loop body or split block,
// and the returning block) are neither the loop's merge nor its continue target, i.e. a selection without a merge
// instruction. The function above is left as it is, byte for byte (gta4_native_loop_watchdog_structured 0 = today).
//
// Here the header keeps its OpLoopMerge and branches unconditionally to a check block that is an ordinary structured
// `if (spent) return;`:
//
//   %header = OpLabel; phis and body instructions unchanged...
//             counter += 1, %spent = counter >= budget ...
//             OpLoopMerge %merge %continue ctl
//             OpBranch %check
//   %check  = OpLabel
//             OpSelectionMerge %resume None
//             OpBranchConditional %spent %expired %resume
//   %expired = OpLabel
//             OpReturn
//   %resume = OpLabel
//             <the header's original OpBranch / OpBranchConditional>
//
// Every CFG edge that left the header now leaves %resume, so every OpPhi parent naming a guarded header is renamed to
// its %resume block (the loop's first body block, its merge block on a while-style exit, a nested header that the
// outer header branches to directly).
//
// Loops that stay unguarded (counted in SpirvLoopWatchdogStats):
//  - a header that is its own continue target (as above: the whole loop is the continue construct);
//  - a header inside the continue construct of another loop (the returning block would stop that loop's back-edge
//    block from post-dominating its continue target; the function above guards such a loop and the module is invalid);
//  - loops of non-void functions (OpReturn is invalid there), as above;
//  - an OpLoopMerge not followed by OpBranch / OpBranchConditional (malformed).
// The counter variable is added only to functions that get at least one guard (the function above adds it to every
// function of a module with a guard).
struct SpirvLoopWatchdogStats {
  uint32_t loops = 0;                  // OpLoopMerge instructions seen
  uint32_t guarded = 0;
  uint32_t skipped_self_continue = 0;  // header == continue target
  uint32_t skipped_in_continue = 0;    // header inside another loop's continue construct
  uint32_t skipped_non_void = 0;
  uint32_t skipped_malformed = 0;
};

inline std::optional<SpirvLoopWatchdogResult> AddSpirvLoopWatchdogStructured(
    const std::vector<uint32_t>& in, uint32_t budget, SpirvLoopWatchdogStats* stats_out = nullptr) {
  constexpr uint16_t kOpLine = 8, kOpTypeVoid = 19, kOpTypeBool = 20, kOpTypeInt = 21, kOpTypePointer = 32,
                     kOpConstant = 43, kOpFunction = 54, kOpFunctionEnd = 56, kOpVariable = 59,
                     kOpLoad = 61, kOpStore = 62, kOpIAdd = 128, kOpUGreaterThanEqual = 174, kOpPhi = 245,
                     kOpLoopMerge = 246, kOpSelectionMerge = 247, kOpLabel = 248, kOpBranch = 249,
                     kOpBranchConditional = 250, kOpSwitch = 251, kOpReturn = 253, kOpNoLine = 317;
  constexpr uint32_t kStorageFunction = 7;
  SpirvLoopWatchdogStats stats;
  const auto finish = [&]() -> std::nullopt_t {
    if (stats_out) *stats_out = stats;
    return std::nullopt;
  };
  if (in.size() < 5 || in[0] != 0x07230203u) return finish();

  uint32_t bound = in[3];
  uint32_t uint_type = 0, bool_type = 0, uint_function_pointer = 0, void_type = 0;
  bool wide_int = false;  // a 64-bit integer type exists: OpSwitch literals may take two words
  size_t first_function = 0;

  struct Guard {
    uint32_t check, expired, resume;
  };
  std::unordered_map<size_t, Guard> guards;            // OpLoopMerge word index -> new blocks
  std::unordered_map<uint32_t, uint32_t> phi_parents;  // guarded header label -> its resume block
  std::unordered_map<size_t, bool> guarded_functions;  // OpFunction word index -> has a guard

  struct Block {
    uint32_t label = 0;
    std::vector<uint32_t> successors;  // labels
    std::vector<uint32_t> switch_words;  // OpSwitch operands after the default (resolved at the function's end)
  };
  struct Loop {
    size_t merge_at;  // word index of the OpLoopMerge
    uint32_t header, merge, cont;
    bool branch_follows;
  };
  std::vector<Block> blocks;
  std::vector<Loop> loops;
  std::unordered_map<uint32_t, uint32_t> block_of;  // label -> index in blocks
  std::vector<uint32_t> stack;
  std::vector<uint8_t> in_construct;
  bool void_function = false, in_function = false;
  size_t function_at = 0;

  const auto end_function = [&]() {
    block_of.clear();
    for (uint32_t b = 0; b < blocks.size(); ++b) block_of[blocks[b].label] = b;
    for (Block& block : blocks) {
      if (block.switch_words.empty()) continue;
      if (!wide_int) {
        // (literal, label) pairs of one word each.
        for (size_t k = 1; k < block.switch_words.size(); k += 2) block.successors.push_back(block.switch_words[k]);
      } else {
        // Literal width unknown without the selector's type: every operand that names a block of this function
        // counts as a target (a literal equal to a label only adds an edge, which can only skip a guard).
        for (const uint32_t word : block.switch_words)
          if (block_of.count(word)) block.successors.push_back(word);
      }
    }
    // blocked[h] = 1: header block h is its own continue target, 2: it lies in another loop's continue construct.
    std::vector<uint8_t> blocked(blocks.size(), 0);
    for (const Loop& loop : loops) {
      // The continue construct: blocks reachable from the continue target without passing the loop's header or its
      // merge block (in a valid module the construct is left only through the back edge or to the merge block).
      const auto start = block_of.find(loop.cont);
      if (start == block_of.end()) continue;
      in_construct.assign(blocks.size(), 0);
      stack.assign(1, start->second);
      in_construct[start->second] = 1;
      while (!stack.empty()) {
        const uint32_t b = stack.back();
        stack.pop_back();
        for (const uint32_t successor : blocks[b].successors) {
          if (successor == loop.merge || (successor == loop.header && loop.header != loop.cont)) continue;
          const auto next = block_of.find(successor);
          if (next == block_of.end() || in_construct[next->second]) continue;
          in_construct[next->second] = 1;
          stack.push_back(next->second);
        }
      }
      for (const Loop& other : loops) {
        const auto header = block_of.find(other.header);
        if (header == block_of.end() || !in_construct[header->second]) continue;
        if (&other == &loop) blocked[header->second] |= 1;
        else blocked[header->second] |= 2;
      }
    }
    bool any = false;
    for (const Loop& loop : loops) {
      ++stats.loops;
      const auto header = block_of.find(loop.header);
      const uint8_t why = header == block_of.end() ? 0 : blocked[header->second];
      if (!void_function) {
        ++stats.skipped_non_void;
      } else if (!loop.branch_follows) {
        ++stats.skipped_malformed;
      } else if (why & 1) {
        ++stats.skipped_self_continue;
      } else if (why & 2) {
        ++stats.skipped_in_continue;
      } else {
        const Guard guard{bound, bound + 1, bound + 2};
        bound += 3;
        guards[loop.merge_at] = guard;
        phi_parents[loop.header] = guard.resume;
        any = true;
      }
    }
    if (any) guarded_functions[function_at] = true;
    blocks.clear();
    loops.clear();
  };

  for (size_t i = 5; i < in.size();) {
    const uint32_t count = in[i] >> 16;
    const uint16_t op = uint16_t(in[i] & 0xFFFF);
    if (!count || i + count > in.size()) return finish();
    const uint32_t* w = in.data() + i;
    if (op == kOpTypeVoid && count >= 2) void_type = w[1];
    if (op == kOpTypeInt && count >= 4) {
      if (w[2] == 32 && w[3] == 0 && !uint_type) uint_type = w[1];
      if (w[2] > 32) wide_int = true;
    }
    if (op == kOpTypeBool && count >= 2 && !bool_type) bool_type = w[1];
    if (op == kOpTypePointer && count >= 4 && w[2] == kStorageFunction && w[3] == uint_type && uint_type)
      uint_function_pointer = w[1];
    if (op == kOpFunction) {
      if (count < 5 || in_function) return finish();
      if (!first_function) first_function = i;
      void_function = void_type && w[1] == void_type;
      in_function = true;
      function_at = i;
    } else if (op == kOpFunctionEnd) {
      if (!in_function) return finish();
      end_function();
      in_function = false;
    } else if (in_function) {
      if (op == kOpLabel) {
        if (count < 2) return finish();
        blocks.emplace_back();
        blocks.back().label = w[1];
      } else if (!blocks.empty()) {
        Block& block = blocks.back();
        if (op == kOpLoopMerge) {
          if (count < 4) return finish();
          bool branch_follows = false;
          if (i + count < in.size()) {
            const uint16_t next = uint16_t(in[i + count] & 0xFFFF);
            branch_follows = next == kOpBranch || next == kOpBranchConditional;
          }
          loops.push_back({i, block.label, w[1], w[2], branch_follows});
        } else if (op == kOpBranch) {
          if (count < 2) return finish();
          block.successors.push_back(w[1]);
        } else if (op == kOpBranchConditional) {
          if (count < 4) return finish();
          block.successors.push_back(w[2]);
          block.successors.push_back(w[3]);
        } else if (op == kOpSwitch) {
          if (count < 3) return finish();
          block.successors.push_back(w[2]);
          block.switch_words.assign(w + 3, w + count);
        }
      }
    }
    i += count;
  }
  if (in_function) return finish();
  if (guards.empty() || !first_function) return finish();

  std::vector<uint32_t> globals;
  auto emit_to = [](std::vector<uint32_t>& out, uint16_t op, std::initializer_list<uint32_t> operands) {
    out.push_back(uint32_t(operands.size() + 1) << 16 | op);
    out.insert(out.end(), operands);
  };
  if (!uint_type) {
    uint_type = bound++;
    emit_to(globals, kOpTypeInt, {uint_type, 32, 0});
  }
  if (!bool_type) {
    bool_type = bound++;
    emit_to(globals, kOpTypeBool, {bool_type});
  }
  if (!uint_function_pointer) {
    uint_function_pointer = bound++;
    emit_to(globals, kOpTypePointer, {uint_function_pointer, kStorageFunction, uint_type});
  }
  const uint32_t zero = bound++, one = bound++, limit = bound++;
  emit_to(globals, kOpConstant, {uint_type, zero, 0});
  emit_to(globals, kOpConstant, {uint_type, one, 1});
  emit_to(globals, kOpConstant, {uint_type, limit, budget});

  SpirvLoopWatchdogResult result;
  std::vector<uint32_t>& out = result.words;
  out.reserve(in.size() + guards.size() * 32 + globals.size() + 64);
  out.insert(out.end(), in.begin(), in.begin() + 5);

  uint32_t counter = 0;
  bool wants_counter = false, first_block = false, counter_initialized = false;
  for (size_t i = 5; i < in.size();) {
    const uint32_t count = in[i] >> 16;
    const uint16_t op = uint16_t(in[i] & 0xFFFF);
    const uint32_t* w = in.data() + i;
    if (i == first_function) out.insert(out.end(), globals.begin(), globals.end());

    if (op == kOpFunction) {
      wants_counter = guarded_functions.count(i) != 0;
      first_block = counter_initialized = false;
      counter = 0;
    } else if (op == kOpFunctionEnd) {
      wants_counter = false;
    }
    // The counter joins the first block's leading OpVariables and is zeroed right after them.
    if (first_block && !counter_initialized && op != kOpVariable && op != kOpLine && op != kOpNoLine) {
      emit_to(out, kOpStore, {counter, zero});
      counter_initialized = true;
      first_block = false;
    }

    if (op == kOpLoopMerge) {
      if (const auto guard = guards.find(i); guard != guards.end()) {
        if (!counter || !counter_initialized) return finish();  // a loop header as a function's first block
        const uint32_t* t = in.data() + i + count;
        const uint32_t t_count = t[0] >> 16;
        const uint32_t value = bound++, next = bound++, spent = bound++;
        emit_to(out, kOpLoad, {uint_type, value, counter});
        emit_to(out, kOpIAdd, {uint_type, next, value, one});
        emit_to(out, kOpStore, {counter, next});
        emit_to(out, kOpUGreaterThanEqual, {bool_type, spent, next, limit});
        out.insert(out.end(), w, w + count);
        emit_to(out, kOpBranch, {guard->second.check});
        emit_to(out, kOpLabel, {guard->second.check});
        emit_to(out, kOpSelectionMerge, {guard->second.resume, 0});
        emit_to(out, kOpBranchConditional, {spent, guard->second.expired, guard->second.resume});
        emit_to(out, kOpLabel, {guard->second.expired});
        out.push_back(uint32_t(1) << 16 | kOpReturn);
        emit_to(out, kOpLabel, {guard->second.resume});
        out.insert(out.end(), t, t + t_count);
        ++result.guarded_loops;
        ++stats.guarded;
        i += count + t_count;
        continue;
      }
    }

    if (op == kOpPhi) {
      const size_t start = out.size();
      out.insert(out.end(), w, w + count);
      for (size_t parent = start + 4; parent < out.size(); parent += 2)
        if (const auto renamed = phi_parents.find(out[parent]); renamed != phi_parents.end())
          out[parent] = renamed->second;
      i += count;
      continue;
    }
    out.insert(out.end(), w, w + count);

    if (op == kOpLabel && wants_counter && !counter) {
      counter = bound++;
      emit_to(out, kOpVariable, {uint_function_pointer, counter, kStorageFunction});
      first_block = true;
    }
    i += count;
  }
  if (!result.guarded_loops) return finish();
  out[3] = bound;
  if (stats_out) *stats_out = stats;
  return result;
}

// gta4_native_loop_watchdog_structured (latched at the first shader load): false = AddSpirvLoopWatchdog, bit for bit.
inline std::optional<SpirvLoopWatchdogResult> AddSpirvLoopWatchdogSelect(const std::vector<uint32_t>& in,
                                                                         uint32_t budget, bool structured) {
  return structured ? AddSpirvLoopWatchdogStructured(in, budget) : AddSpirvLoopWatchdog(in, budget);
}

}  // namespace rex::graphics::gta4_native
