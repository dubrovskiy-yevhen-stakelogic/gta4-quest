#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace rex::graphics::gta4_native {

// A saturated lifetime disables memoization permanently. Reusing an epoch after
// destroying pipelines could otherwise resurrect an old Vulkan handle.
class NativePipelineLookupLifetime {
 public:
  explicit NativePipelineLookupLifetime(uint64_t epoch = 1) : epoch_(epoch) {}
  uint64_t epoch() const { return epoch_; }
  void Invalidate() {
    epoch_ = epoch_ && epoch_ != std::numeric_limits<uint64_t>::max() ? epoch_ + 1 : 0;
  }

 private:
  uint64_t epoch_;
};

template <size_t ColorTargetCount>
struct NativePipelineLookupContext {
  uint64_t lifetime = 0;
  uint64_t pipeline_layout = 0;
  std::array<uint32_t, ColorTargetCount> color_formats{};
  uint32_t depth_format = 0;
  uint32_t color_attachment_mask = 0;
  uint32_t color_write_mask = 0;
  uint32_t samples = 0;
  uint32_t guest_samples = 0;
  uint32_t width = 0;
  uint32_t height = 0;
  uint32_t primitive_type = 0;
  uint32_t user_pointer_stride = 0;
  uint32_t descriptor_backend = 0;
  uint32_t shader_override_mode = 0;
  uint32_t modern_shader_settings = 0;
  bool depth_stencil_attachment_active = false;
  bool uses_presenter = false;
  bool primitive_restart_enable = false;
  bool host_fog = false;
  bool early_fragment_tests = false;
  bool colorless_fragment = false;
  bool empty_fragment = false;
  bool nfg_null_fs = false;  // N0 ceiling bit 1024 (quest/nfg/nfg_ceiling.inc)
  bool n5_seft = false;      // N5 S-EFT on a sun-family draw (quest/n5/n5_cvars.inc)

  bool operator==(const NativePipelineLookupContext&) const = default;
};

// Lives inline in an immutable pipeline-state snapshot. Successful validation
// can be reused by its later draw without rebuilding or hashing a pipeline key.
// The owner pointer rejects a memo copied into another snapshot. The context
// covers renderer/target inputs; fixed state is compared memberwise, not hashed
// or compared through padding bytes. Null results are never cached, preserving
// asynchronous compilation and every failure/retry path.
//
// Only the first count_ slots hold stored entries (Store fills 0..3 in order,
// then overwrites round-robin), so lookups scan only those and a copy copies
// only those. The unused slots are never initialized or read. This is a pure
// refactor with identical results: before, the never-stored slots had a null
// pipeline (and a null owner), which every Find/FindSigned skipped and Store
// never matched. It matters because every new pipeline snapshot copies
// pipeline_state_'s memo, which is never stored into: the copy is now two words
// instead of ~1.5 KB, and FindSigned on it returns at once.
template <typename FixedState, size_t ColorTargetCount, typename Pipeline>
class NativePipelineLookupMemo {
 public:
  using Context = NativePipelineLookupContext<ColorTargetCount>;

  NativePipelineLookupMemo() {}
  NativePipelineLookupMemo(const NativePipelineLookupMemo& other) { CopyFrom(other); }
  NativePipelineLookupMemo& operator=(const NativePipelineLookupMemo& other) {
    if (this != &other) CopyFrom(other);
    return *this;
  }

  Pipeline Find(const void* owner, const FixedState& fixed, const Context& context) const {
    if (!owner || !context.lifetime) return Pipeline{};
    for (size_t i = 0; i < count_; ++i) {
      const Entry& entry = slots_.entries[i];
      if (entry.pipeline && owner == entry.owner && context == entry.context &&
          fixed == entry.fixed) return entry.pipeline;
    }
    return Pipeline{};
  }

  // signature: a 64-bit hash of the memo fixed state taken where the state
  // was captured (0 = none). Equal signatures stand for equal fixed states.
  Pipeline FindSigned(const void* owner, uint64_t signature, const Context& context) const {
    if (!count_ || !owner || !context.lifetime || !signature) return Pipeline{};
    for (size_t i = 0; i < count_; ++i) {
      const Entry& entry = slots_.entries[i];
      if (entry.pipeline && entry.signature == signature && owner == entry.owner &&
          context == entry.context) return entry.pipeline;
    }
    return Pipeline{};
  }

  void Store(const void* owner, const FixedState& fixed, const Context& context, Pipeline pipeline,
             uint64_t signature = 0) {
    if (!owner || !context.lifetime || !pipeline) {
      return;
    }
    for (size_t i = 0; i < count_; ++i) {
      Entry& entry = slots_.entries[i];
      if (entry.owner == owner && entry.context == context && entry.fixed == fixed) {
        entry.pipeline = pipeline;
        if (signature) entry.signature = signature;
        return;
      }
    }
    slots_.entries[next_] = Entry{owner, fixed, context, pipeline, signature};
    next_ = (next_ + 1) % kSlots;
    if (count_ < kSlots) ++count_;
  }

 private:
  static constexpr size_t kSlots = 4;
  struct Entry {
    const void* owner = nullptr;
    FixedState fixed{};
    Context context{};
    Pipeline pipeline{};
    uint64_t signature = 0;
  };
  // Raw slots: constructing a memo initializes none of them.
  union Slots {
    Slots() {}
    Entry entries[kSlots];
  };
  void CopyFrom(const NativePipelineLookupMemo& other) {
    for (size_t i = 0; i < other.count_; ++i) slots_.entries[i] = other.slots_.entries[i];
    count_ = other.count_;
    next_ = other.next_;
  }
  Slots slots_;
  size_t count_ = 0;
  size_t next_ = 0;
};

}  // namespace rex::graphics::gta4_native
