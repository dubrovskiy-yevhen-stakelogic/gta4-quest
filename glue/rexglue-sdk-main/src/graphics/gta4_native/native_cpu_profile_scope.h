#pragma once
#include <rex/chrono/clock.h>
#include <atomic>
#include <cstdint>
#include <type_traits>
#include <utility>
#include "native_cpu_profile.h"

namespace rex::graphics::gta4_native::profile {
inline thread_local CpuRecorder* current_cpu_recorder = nullptr;
// gta4_quest_recorder_lean: live CpuRecorderBindings with a recorder, plus 1
// while the gate is off (the default: always read the TLS). Only
// CpuRecorderBinding writes current_cpu_recorder, and it restores the prior
// value, so while this is 0 the TLS is null on every thread: the scopes skip the
// thread_local access (a tlsdesc resolver call in the dlopen'ed library, about
// 15 per draw). A thread's own increment is always visible to its own loads.
inline std::atomic<uint32_t> cpu_recorder_tls_live{1};
inline std::atomic<bool> cpu_recorder_tls_pinned{true};
inline CpuRecorder* CurrentCpuRecorder() {
  return cpu_recorder_tls_live.load(std::memory_order_relaxed) ? current_cpu_recorder : nullptr;
}
// gate: true = skip the TLS read while no recorder is bound (identical result).
inline void SetCpuRecorderTlsGate(bool gate) {
  const bool pin = !gate;
  if (cpu_recorder_tls_pinned.exchange(pin, std::memory_order_relaxed) != pin) {
    if (pin)
      cpu_recorder_tls_live.fetch_add(1, std::memory_order_relaxed);
    else
      cpu_recorder_tls_live.fetch_sub(1, std::memory_order_relaxed);
  }
}
inline uint64_t CpuTick() {
  return rex::chrono::Clock::QueryHostTickCount();
}
class CpuScope {
 public:
  explicit CpuScope(CpuOp op) : owner_(CurrentCpuRecorder()) {
    if (owner_ && owner_->active())
      token_ = owner_->Enter(op, CpuTick());
  }
  ~CpuScope() { End(); }
  void End() {
    if (token_) {
      owner_->Leave(token_, CpuTick());
      token_ = {};
    }
  }
  CpuScope(const CpuScope&) = delete;
  CpuScope& operator=(const CpuScope&) = delete;

 private:
  CpuRecorder* owner_ = nullptr;
  CpuRecorder::Token token_{};
};
class CpuPhaseScope {
 public:
  explicit CpuPhaseScope(CpuPhase phase) : owner_(CurrentCpuRecorder()) {
    if (owner_)
      prior_ = owner_->SetPhase(phase);
  }
  ~CpuPhaseScope() {
    if (owner_)
      owner_->SetPhase(prior_);
  }
  void Set(CpuPhase phase) {
    if (owner_)
      owner_->SetPhase(phase);
  }

 private:
  CpuRecorder* owner_ = nullptr;
  CpuPhase prior_ = CpuPhase::kPublish;
};
class CpuContextScope {
 public:
  explicit CpuContextScope(CpuContext context) : owner_(CurrentCpuRecorder()) {
    if (owner_)
      prior_ = owner_->SetContext(context);
  }
  // Builds the context only while a capture is running: per-command contexts
  // otherwise chase pipeline and shader pointers for nothing.
  template <typename MakeContext,
            typename = std::enable_if_t<std::is_invocable_r_v<CpuContext, MakeContext&>>>
  explicit CpuContextScope(MakeContext&& make)
      : owner_(ActiveRecorder(CurrentCpuRecorder())) {
    if (owner_)
      prior_ = owner_->SetContext(make());
  }
  ~CpuContextScope() {
    if (owner_)
      owner_->SetContext(prior_);
  }

 private:
  static CpuRecorder* ActiveRecorder(CpuRecorder* recorder) {
    return recorder && recorder->active() ? recorder : nullptr;
  }
  CpuRecorder* owner_ = nullptr;
  CpuContext prior_{};
};
class CpuRecorderBinding {
 public:
  explicit CpuRecorderBinding(CpuRecorder* recorder)
      : prior_(current_cpu_recorder), counted_(recorder != nullptr) {
    if (counted_)
      cpu_recorder_tls_live.fetch_add(1, std::memory_order_relaxed);
    current_cpu_recorder = recorder;
  }
  ~CpuRecorderBinding() {
    current_cpu_recorder = prior_;
    if (counted_)
      cpu_recorder_tls_live.fetch_sub(1, std::memory_order_relaxed);
  }
  CpuRecorderBinding(const CpuRecorderBinding&) = delete;
  CpuRecorderBinding& operator=(const CpuRecorderBinding&) = delete;

 private:
  CpuRecorder* prior_;
  bool counted_;
};
template <typename Fn>
decltype(auto) CpuCall(CpuOp op, Fn&& fn) {
  CpuScope scope(op);
  return std::forward<Fn>(fn)();
}
inline uint64_t CalibrateCpuClock() {
  uint64_t best = UINT64_MAX;
  for (unsigned i = 0; i < 256; ++i) {
    auto a = CpuTick();
    auto b = CpuTick();
    if (b >= a)
      best = std::min(best, b - a);
  }
  return best == UINT64_MAX ? 0 : best;
}
}  // namespace rex::graphics::gta4_native::profile
