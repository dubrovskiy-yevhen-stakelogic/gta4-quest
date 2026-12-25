#pragma once
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <thread>
#include <utility>

namespace rex::graphics::gta4_native {

// Title counts only new snapshots. The render mutex serializes Present and CanStage.
// Only one unfinished frame at a time. Neither Present nor synchronous
// operations may borrow capacity, even when a burst spans multiple frames.
struct TextureBurst {
  std::atomic<uint32_t> captures{0}, frame{1};
  uint64_t until_ns = 0;
  uint32_t overlaps = 0, remaining = 0, vehicle_overlaps = 0;
  bool vehicle = false;
  static bool VehicleLease(int64_t now, int64_t observed) {
    return observed > 0 && now >= observed && now-observed <= 650000000;
  }

  bool Capture() { return captures.fetch_add(1, std::memory_order_relaxed) >= 11; }
  void Present(uint64_t now, bool drive = false) {
    vehicle = false;
    frame.fetch_add(1, std::memory_order_relaxed);
    // With two presents in flight the heavy recorder work may first block
    // title at N+2. Never extend the wall deadline on the intervening Present.
    if (captures.exchange(0, std::memory_order_relaxed) >= 24) {
      until_ns = now + 80000000;
      remaining = 2;
    } else if (!remaining || !--remaining || now >= until_ns) {
      // The recorder can be blocked even without a texture burst.
      // Permit only asynchronous work for the next *unfinished* frame,
      // bounded by one 36 Hz period from the preceding Present.
      remaining = 0;
      vehicle = drive;
      until_ns = drive ? now + 27777778 : 0;
    }
  }
  bool CanStage(bool async_batch, bool space, uint32_t queued, uint32_t cap, uint64_t now) {
    if (!async_batch || !space || cap != 2 || queued != cap || !until_ns || now >= until_ns)
      return false;
    if (vehicle) ++vehicle_overlaps;
    ++overlaps;
    return true;
  }
};

// One producer of hints, one allocating worker, one consumer. Allocation and
// destruction are always outside the mutex. Neither render path waits for a job.
// Outputs are detached handle bundles, never submitted or referenced by descriptors.
template <typename Request, typename Output, size_t N = 512>
class TexturePrep {
 public:
  using Create = std::function<bool(const Request&, Output&)>;
  using Release = std::function<void(Output&)>;
  std::atomic<uint32_t> offered{0}, made{0}, hits{0}, discarded{0};

  ~TexturePrep() { Stop(); }
  // Start and Stop are serialized by the device owner, Offer may race either.
  void Start(Create create, Release release, uint64_t limit) {
    std::lock_guard guard(mutex_);
    if (running_) return;
    create_ = std::move(create);
    release_ = std::move(release);
    limit_ = limit;
    running_ = true;
    worker_ = std::thread([this] { Run(); });
  }
  void Stop() {
    {
      std::lock_guard guard(mutex_);
      running_ = false;
    }
    cv_.notify_one();
    if (worker_.joinable()) worker_.join();
  }
  bool Offer(uint64_t gen, Request request) {
    std::unique_lock guard(mutex_, std::try_to_lock);
    if (!guard || !running_ || !gen || count_ == N || bytes_ >= limit_) return false;
    Slot& s = slots_[gen % N];
    if (s.gen) return false;
    s.gen = gen;
    fifo_[(head_ + count_) % N] = {gen, std::move(request)};
    ++count_;
    offered.fetch_add(1, std::memory_order_relaxed);
    guard.unlock();
    cv_.notify_one();
    return true;
  }
  // A miss, a pool hit or an incompatible actual description cancels the hint.
  template <typename Match>
  bool Take(uint64_t gen, Match match, Output& out) {
    std::unique_lock guard(mutex_, std::try_to_lock);
    if (!guard || !running_ || !gen) return false;
    Slot& s = slots_[gen % N];
    if (s.gen != gen) return false;
    if (!s.ready) {
      s.gen = 0;
      return false;
    }
    if (!match(s.value)) return false;  // the worker reaps unused objects
    bytes_ -= s.value.bytes;
    out = std::exchange(s, Slot{}).value;
    hits.fetch_add(1, std::memory_order_relaxed);
    return true;
  }
 private:
  struct Job { uint64_t gen; Request request; };
  struct Slot { uint64_t gen = 0; bool ready = false; Output value{}; };
  void Run() {
    std::unique_lock lock(mutex_);
    for (;;) {
      if (running_ && !count_) {
        if (!bytes_) cv_.wait(lock, [&] { return !running_ || count_; });
        else cv_.wait_for(lock, std::chrono::milliseconds(96), [&] { return !running_ || count_; });
      }
      if (!running_ || !count_) {
        // On stop no new offers are accepted. An idle reap can be interrupted.
        if (!running_) count_ = 0;
        for (auto& s : slots_) {
          if (running_ && count_) break;
          auto old = std::exchange(s, Slot{});
          if (!old.ready) continue;
          bytes_ -= old.value.bytes;
          lock.unlock();
          release_(old.value);
          discarded.fetch_add(1, std::memory_order_relaxed);
          lock.lock();
        }
        if (!running_ && !count_ && !bytes_) return;
        continue;
      }
      const auto job = std::move(fifo_[head_]);
      head_ = (head_ + 1) % N;
      --count_;
      auto& s = slots_[job.gen % N];
      if (s.gen != job.gen) continue;
      if (bytes_ >= limit_) {
        s.gen = 0;
        continue;
      }
      Output value{};
      lock.unlock();
      const bool ok = create_(job.request, value);
      lock.lock();
      if (ok) made.fetch_add(1, std::memory_order_relaxed);
      if (running_ && s.gen == job.gen && ok && value.bytes && value.bytes <= limit_ - bytes_) {
        bytes_ += value.bytes;
        s.value = std::move(value);
        s.ready = true;
      } else {
        if (s.gen == job.gen) s.gen = 0;
        if (ok) {
          lock.unlock();
          release_(value);
          discarded.fetch_add(1, std::memory_order_relaxed);
          lock.lock();
        }
      }
    }
  }
  std::mutex mutex_;
  std::condition_variable cv_;
  std::array<Job, N> fifo_{};
  std::array<Slot, N> slots_{};
  size_t head_ = 0, count_ = 0;
  uint64_t bytes_ = 0, limit_ = 0;
  bool running_ = false;
  Create create_;
  Release release_;
  std::thread worker_;
};
}  // namespace rex::graphics::gta4_native
