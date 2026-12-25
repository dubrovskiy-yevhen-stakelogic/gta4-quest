#pragma once
#include <atomic>
#include <cstdint>

// The ticket is sampled before the guest reads its counters. Waiting on
// this private generation never exposes guest memory to the kernel. It
// cannot complete a guest frame: the caller re-reads both counters.
namespace quest_frame_event {
struct Event {
  using Word = std::atomic<uint32_t>;
  static_assert(sizeof(Word)==4 && Word::is_always_lock_free);
  alignas(4) Word sequence{0};
  Word sleepers{0};

  uint32_t Ticket() const noexcept { return sequence.load(std::memory_order_acquire); }

  template<class Wake>
  void Publish(Wake wake) noexcept {
    sequence.fetch_add(1, std::memory_order_seq_cst);
    if (sleepers.load(std::memory_order_seq_cst)) wake(&sequence);
  }
  template<class Block>
  bool Park(uint32_t expected, Block block) noexcept {
    sleepers.fetch_add(1, std::memory_order_seq_cst);
    // Either Publish sees a registered sleeper or our second check sees
    // the publication. The kernel compares once more before sleeping.
    bool changed = sequence.load(std::memory_order_seq_cst) != expected;
    if (!changed) {
      block(&sequence, expected);
      changed = Ticket() != expected;
    }
    sleepers.fetch_sub(1, std::memory_order_seq_cst);
    return changed;
  }
};
// The cutscene consumer checks the first queued job, then sleeps 10 ms
// only on failure. Replace the poll with an interruptible wait on the same
// handle. Only a real timeout pays for the immediately following delay.
struct CameraWait {
  static constexpr uint32_t kPoll = 0x828497BC;
  static constexpr uint32_t kQueue = 0x82679A28;
  static constexpr uint32_t kSleep = 0x82679A78;
  uint32_t timeout_sp = 0;
  static bool Eligible(uint32_t lr, uint32_t caller, uint32_t handle, uint32_t timeout) {
    return lr == kPoll && caller == kQueue && handle && !timeout;
  }
  void Finish(uint32_t sp, uint32_t result) {
    timeout_sp = result == 0x102u ? sp : 0;  // WAIT_TIMEOUT, not an abandoned or invalid handle
  }
  bool Paid(uint32_t lr, uint32_t sp, uint32_t delay) {
    const bool paid = lr == kSleep && sp && sp == timeout_sp && delay == 10;
    timeout_sp = 0;
    return paid;
  }
};
#if defined(__ANDROID__)
__attribute__((visibility("default"))) bool CameraWaitOn() noexcept;
__attribute__((visibility("default"))) void CameraWaitResult(uint32_t result) noexcept;
__attribute__((visibility("default"))) uint32_t Ticket() noexcept;
__attribute__((visibility("default"))) void Park(uint32_t ticket) noexcept;
__attribute__((visibility("default"))) void Publish() noexcept;
#endif
}
