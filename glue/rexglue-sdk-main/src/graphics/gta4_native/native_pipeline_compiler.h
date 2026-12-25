#pragma once

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace rex::graphics::gta4_native {

// One compiler, with bounded admission including unconsumed results. Callers
// publish results on their owner thread. Stop joins the active driver calls;
// shader modules, layouts, caches and the device must outlive this object.
//
// PRECOMP S2: SetWorkers(n) runs n worker threads on the same queue (default 1 = the single worker of before,
// unchanged behaviour). Extra workers retire when n drops: each finishes the job it is in, then exits, and SetWorkers
// joins it. The active count is a counter (any worker may be in a driver call); the idle callback runs only when the
// LAST active worker finds the queue empty (never two at once). WaitAnyResult(timeout) blocks the owner until a result
// is ready, nothing is left to run, or the timeout.
// Vulkan: concurrent vkCreate*Pipelines on one VkPipelineCache are legal (the cache is created without
// VK_PIPELINE_CACHE_CREATE_EXTERNALLY_SYNCHRONIZED_BIT). Host test: quest/xr/tests/npc_workers_tests.cpp.
template <typename Key, typename Result, typename Hash>
class NativePipelineCompiler {
 public:
  using Compile = std::function<Result()>;
  // on_start(worker index): called first on each worker thread (naming / affinity); index 0 = the permanent worker.
  explicit NativePipelineCompiler(size_t capacity, std::function<void()> idle = {},
                                  std::function<void(size_t)> on_start = {})
      : capacity_(std::max<size_t>(capacity, 1)), idle_(std::move(idle)), on_start_(std::move(on_start)) {
    std::lock_guard lock(mutex_);
    wanted_ = 1;
    slot_epoch_.assign(1, 0);
    threads_.emplace_back([this] { Run(0, 0); });
  }
  ~NativePipelineCompiler() { Stop(); }
  NativePipelineCompiler(const NativePipelineCompiler&) = delete;
  NativePipelineCompiler& operator=(const NativePipelineCompiler&) = delete;

  bool Enqueue(const Key& key, Compile compile, bool demanded = false) {
    std::lock_guard lock(mutex_);
    if (stopping_) {
      return false;
    }
    if (jobs_.contains(key)) {
      return true;
    }
    if (jobs_.size() >= capacity_) {
      if (!demanded || queue_.empty()) {
        return false;
      }
      // Drop only an unstarted speculative recipe to admit an exact first use.
      jobs_.erase(queue_.back());
      queue_.pop_back();
    }
    auto job = std::make_shared<Job>();
    job->compile = std::move(compile);
    jobs_.emplace(key, job);
    if (demanded) {
      queue_.push_front(key);
    } else {
      queue_.push_back(key);
    }
    changed_.notify_all();
    return true;
  }

  // Demand promotes an existing speculative job, preserving exact deduplication.
  // No renderer state or Vulkan lifetime is changed while waiting.
  std::optional<Result> Take(const Key& key, bool wait) {
    std::unique_lock lock(mutex_);
    const auto found = jobs_.find(key);
    if (found == jobs_.end()) {
      return std::nullopt;
    }
    const auto job = found->second;
    if (wait && !job->result) {
      const auto queued = std::find(queue_.begin(), queue_.end(), key);
      if (queued != queue_.end() && queued != queue_.begin()) {
        queue_.erase(queued);
        queue_.push_front(key);
      }
      changed_.notify_all();
      changed_.wait(lock, [&] { return job->result.has_value() || stopping_; });
    }
    if (!job->result) {
      return std::nullopt;
    }
    Result result = std::move(*job->result);
    jobs_.erase(key);
    --ready_;
    return result;
  }

  std::vector<std::pair<Key, Result>> TakeCompleted() {
    std::lock_guard lock(mutex_);
    std::vector<std::pair<Key, Result>> completed;
    for (auto it = jobs_.begin(); it != jobs_.end();) {
      if (it->second->result) {
        completed.emplace_back(it->first, std::move(*it->second->result));
        it = jobs_.erase(it);
        --ready_;
      } else {
        ++it;
      }
    }
    return completed;
  }

  bool Contains(const Key& key) const {
    std::lock_guard lock(mutex_);
    return jobs_.contains(key);
  }
  void WaitUntilIdle() {
    std::unique_lock lock(mutex_);
    changed_.wait(lock, [this] { return !active_ && queue_.empty(); });
  }

  // PRECOMP S2: the number of worker threads (>= 1). Raising starts the new workers at once; lowering retires the
  // highest ones after their in-flight job. join = true: joined here (blocks at most one job per retired worker);
  // join = false: never blocks (the render thread after a skip / time cap): the retired threads are joined by the next
  // joining SetWorkers or by Stop. Returns the count.
  size_t SetWorkers(size_t n, bool join = true) {
    n = std::max<size_t>(n, 1);
    std::vector<std::thread> retired;
    {
      std::lock_guard lock(mutex_);
      if (stopping_) {
        return threads_.size();
      }
      wanted_ = n;
      changed_.notify_all();
      while (threads_.size() > n) {
        // (the slot's epoch moves on, so a retired thread still in its job exits after it even when a later SetWorkers
        // raises the count again and a new thread takes the same index)
        ++slot_epoch_[threads_.size() - 1];
        retired_.push_back(std::move(threads_.back()));
        threads_.pop_back();
      }
      if (join) {
        retired.swap(retired_);
      }
    }
    for (std::thread& t : retired) if (t.joinable()) t.join();
    std::lock_guard lock(mutex_);
    while (!stopping_ && threads_.size() < wanted_) {
      const size_t index = threads_.size();
      if (slot_epoch_.size() <= index) slot_epoch_.resize(index + 1, 0);
      const uint64_t epoch = slot_epoch_[index];
      threads_.emplace_back([this, index, epoch] { Run(index, epoch); });
    }
    return threads_.size();
  }
  size_t Workers() const {
    std::lock_guard lock(mutex_);
    return threads_.size();
  }
  // Jobs admitted and not finished yet (queued or in a driver call); results finished and not taken yet.
  size_t InFlight() const {
    std::lock_guard lock(mutex_);
    return jobs_.size() - ready_;
  }
  // Every admitted job (queued, running, or a result not taken yet): never above the capacity.
  size_t Admitted() const {
    std::lock_guard lock(mutex_);
    return jobs_.size();
  }
  size_t Ready() const {
    std::lock_guard lock(mutex_);
    return ready_;
  }
  // Blocks until a result is ready to take, nothing is queued or running, Stop, or the timeout. True = a result is
  // ready.
  bool WaitAnyResult(std::chrono::milliseconds timeout) {
    std::unique_lock lock(mutex_);
    changed_.wait_for(lock, timeout, [this] { return ready_ > 0 || stopping_ || (queue_.empty() && !active_); });
    return ready_ > 0;
  }

  void Stop() {
    std::vector<std::thread> threads;
    {
      std::lock_guard lock(mutex_);
      stopping_ = true;
      queue_.clear();
      changed_.notify_all();
      threads.swap(threads_);
      for (std::thread& t : retired_) threads.push_back(std::move(t));
      retired_.clear();
    }
    for (std::thread& t : threads) if (t.joinable()) t.join();
  }

 private:
  struct Job {
    Compile compile;
    std::optional<Result> result;
  };
  // epoch: the slot's epoch when this thread was started; a retire moves the slot's epoch on (SetWorkers).
  void Run(size_t index, uint64_t epoch) {
    if (on_start_) {
      try {
        on_start_(index);
      } catch (...) {
      }
    }
    std::unique_lock lock(mutex_);
    for (;;) {
      changed_.wait(lock, [this, index, epoch] {
        return stopping_ || index >= wanted_ || slot_epoch_[index] != epoch || !queue_.empty();
      });
      if (stopping_) {
        return;
      }
      if (index >= wanted_ || slot_epoch_[index] != epoch) {
        return;  // retired by SetWorkers (joined by a joining SetWorkers or by Stop)
      }
      const Key key = queue_.front();
      queue_.pop_front();
      const auto job = jobs_.at(key);
      ++active_;
      lock.unlock();
      Result result{};
      try {
        result = job->compile();
      } catch (...) {
        // Allocation/cache I/O failure is an unsuccessful job, never process
        // termination on a background thread. The owner retains exact fallback.
      }
      lock.lock();
      job->result = std::move(result);
      job->compile = {};
      ++ready_;
      --active_;
      changed_.notify_all();
      if (!stopping_ && queue_.empty() && !active_ && idle_) {
        ++active_;
        lock.unlock();
        try {
          idle_();
        } catch (...) {
        }
        lock.lock();
        --active_;
        changed_.notify_all();
      }
    }
  }

  const size_t capacity_;
  std::function<void()> idle_;
  std::function<void(size_t)> on_start_;
  mutable std::mutex mutex_;
  std::condition_variable changed_;
  bool stopping_ = false;
  size_t active_ = 0;  // workers inside a job or the idle callback
  size_t ready_ = 0;   // jobs with a result not taken yet
  size_t wanted_ = 1;
  std::vector<uint64_t> slot_epoch_;  // per worker index: moved on at each retire of that index (under mutex_)
  std::deque<Key> queue_;
  std::unordered_map<Key, std::shared_ptr<Job>, Hash> jobs_;
  std::vector<std::thread> threads_;
  std::vector<std::thread> retired_;  // retired by SetWorkers(n, false), not joined yet
};

}  // namespace rex::graphics::gta4_native
