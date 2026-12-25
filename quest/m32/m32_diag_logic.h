// Issue 5 diagnostics (analysis, issue 5 "FIX (b)" and "(d)"). Pure logic, standard library only (host test
// quest/m32/tests/m32_diag_tests.cpp, run_m32_diag_tests.sh). Included inside namespace rex::graphics::gta4_native by
// graphics_system.cpp (through quest/m32/m32_diag.inc) and at global scope by the test; every function is inline.
//
//   InsertWhy*      gta4_quest_t5_insert_why (count only): why the T5 (d) vertex-stream table
//                   (graphics_system.h kQuestStreamSlots, 2048 direct-mapped slots, QuestUploadVertexStream) inserts.
//   BindFailLimiter gta4_quest_binding_fail_log_limit: at most N "required-binding-failed" lines per texture handle per
//                   5 s window, plus one summary line per window that suppressed any.
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <string>
#include <unordered_map>

namespace quest_m32 {

// ---- the stream table's insert reasons ---------------------------------------------------------------------------
// An insert = the slot now names another (resource, entry, key) than before (today's kQuestT5StreamInserts). The
// reasons, exclusive, in this order:
//   kWhyKey       the slot held this resource with another key (declaration / shader hash, stream offset, stride)
//   kWhyEntry     the slot held this resource and key, but the persistent entry is another one (the persistent map
//                 was cleared: persistent_buffer_epoch_, or the entry was evicted and recreated)
//   kWhyCollide   this exact slot hash (resource, generation, key) was inserted before and lost its slot since: a
//                 direct-mapped collision (a 2-way / larger table would have kept it)
//   kWhyNew       the guest buffer handle was never inserted before (a new resource)
//   kWhyInvalidate the handle was inserted before with another generation: the guest buffer's content changed and the
//                 producer made a new resource for it (the S4 buffer watch invalidation path)
//   kWhyOtherKey  the same handle and generation, a hash not seen before: the resource drawn with another key for the
//                 first time
// Orthogonal counts: cold (the slot was empty), uploaded (the call created a persistent entry: data was copied),
// refresh (not an insert: same resource / entry / key, only the slot's persistent epoch was stale).
enum InsertWhy : uint32_t {
  kWhyKey = 0,
  kWhyEntry,
  kWhyCollide,
  kWhyNew,
  kWhyInvalidate,
  kWhyOtherKey,
  kWhyCount,
};
inline const char* InsertWhyName(uint32_t w) {
  static const char* names[kWhyCount] = {"key", "entry", "collide", "new", "inval", "otherkey"};
  return w < kWhyCount ? names[w] : "?";
}
struct InsertFacts {
  bool same_resource = false;  // slot.resource == this resource
  bool same_key = false;       // ... and slot.key == this key
  bool seen_hash = false;      // this slot hash was inserted before (InsertWhyTracker)
  bool seen_handle = false;    // the guest handle was inserted before
  bool same_generation = false;  // ... with this generation
};
inline InsertWhy ClassifyInsert(const InsertFacts& f) {
  if (f.same_resource) return f.same_key ? kWhyEntry : kWhyKey;
  if (f.seen_hash) return kWhyCollide;
  if (!f.seen_handle) return kWhyNew;
  if (!f.same_generation) return kWhyInvalidate;
  return kWhyOtherKey;
}

// Two generations of a hash map: lookups see both, inserts go to the current one; when it reaches `cap` entries the
// old generation is dropped and the current one becomes old (bounded memory: <= 2 * cap entries; a key not touched for
// two generations is forgotten, which only turns a later collide / invalidate into new / otherkey).
template <class V>
class GenMap {
 public:
  explicit GenMap(size_t cap = 1u << 17) : cap_(cap) {}
  const V* Find(uint64_t k) const {
    auto it = cur_.find(k);
    if (it != cur_.end()) return &it->second;
    it = old_.find(k);
    return it != old_.end() ? &it->second : nullptr;
  }
  void Put(uint64_t k, const V& v) {
    if (cur_.size() >= cap_) {
      old_.swap(cur_);
      cur_.clear();
      ++rotations_;
    }
    cur_[k] = v;
  }
  size_t Size() const { return cur_.size() + old_.size(); }
  uint64_t Rotations() const { return rotations_; }
  void Clear() {
    cur_.clear();
    old_.clear();
  }

 private:
  size_t cap_;
  std::unordered_map<uint64_t, V> cur_, old_;
  uint64_t rotations_ = 0;
};

class InsertWhyTracker {
 public:
  explicit InsertWhyTracker(size_t cap = 1u << 17) : hashes_(cap), handles_(cap) {}
  // One insert: the slot's facts before it is overwritten, the slot hash, the resource's guest handle / generation.
  InsertWhy Note(bool same_resource, bool same_key, uint64_t slot_hash, uint32_t handle, uint64_t generation) {
    InsertFacts f;
    f.same_resource = same_resource;
    f.same_key = same_key;
    f.seen_hash = hashes_.Find(slot_hash) != nullptr;
    const uint64_t* g = handles_.Find(handle);
    f.seen_handle = g != nullptr;
    f.same_generation = g && *g == generation;
    hashes_.Put(slot_hash, 1);
    handles_.Put(handle, generation);
    return ClassifyInsert(f);
  }
  void Clear() {
    hashes_.Clear();
    handles_.Clear();
  }
  size_t Size() const { return hashes_.Size() + handles_.Size(); }

 private:
  GenMap<uint8_t> hashes_;
  GenMap<uint64_t> handles_;
};

// The suffix of the t5-tables/frame line (per recorded frame, as the line's other stream counts).
struct InsertWhyCounts {
  std::array<uint64_t, kWhyCount> why{};
  uint64_t cold = 0, uploaded = 0, refresh = 0;
};
inline std::string InsertWhyLine(const InsertWhyCounts& c, uint64_t frames) {
  const double f = frames ? double(frames) : 1.0;
  char line[320];
  std::snprintf(line, sizeof(line),
                " | insert-why key=%.1f entry=%.1f collide=%.1f new=%.1f inval=%.1f otherkey=%.1f cold=%.1f "
                "uploaded=%.1f refresh=%.1f",
                double(c.why[kWhyKey]) / f, double(c.why[kWhyEntry]) / f, double(c.why[kWhyCollide]) / f,
                double(c.why[kWhyNew]) / f, double(c.why[kWhyInvalidate]) / f, double(c.why[kWhyOtherKey]) / f,
                double(c.cold) / f, double(c.uploaded) / f, double(c.refresh) / f);
  return line;
}

// ---- the binding-fail log limiter ----------------------------------------------------------------------------
// Per window of window_ns (5 s), each texture handle gets at most `limit` lines; handles beyond kBindFailHandles in one
// window share one bucket (handle kBindFailOther) with the same limit. limit 0 = every line (today). A window that
// suppressed lines yields one summary line, produced at the first Note / Flush after it ended.
inline constexpr size_t kBindFailHandles = 64;
inline constexpr uint32_t kBindFailOther = 0xFFFFFFFFu;
inline constexpr int64_t kBindFailWindowNs = 5000000000ll;
class BindFailLimiter {
 public:
  struct Entry {
    uint32_t handle = 0;
    uint32_t logged = 0;
    uint64_t total = 0;
  };
  // true = log this line. `summary` gets the closed window's summary (empty when none is due).
  bool Note(uint32_t handle, int64_t now_ns, uint32_t limit, std::string* summary) {
    if (summary) summary->clear();
    if (!limit) return true;
    Roll(now_ns, summary);
    Entry* e = nullptr;
    for (size_t i = 0; i < n_; ++i) {
      if (e_[i].handle == handle) {
        e = &e_[i];
        break;
      }
    }
    if (!e) {
      if (n_ < kBindFailHandles - 1) {
        e = &e_[n_++];
        *e = Entry{};
        e->handle = handle;
      } else {  // the last entry is the shared bucket of the handles that did not fit
        ++overflow_;
        if (n_ == kBindFailHandles - 1) {
          e_[n_] = Entry{};
          e_[n_++].handle = kBindFailOther;
        }
        e = &e_[kBindFailHandles - 1];
      }
    }
    ++e->total;
    ++total_;
    if (e->logged < limit) {
      ++e->logged;
      ++logged_;
      return true;
    }
    ++suppressed_;
    return false;
  }
  // The periodic report: emits a due summary without a new failure.
  void Flush(int64_t now_ns, std::string* summary) {
    if (summary) summary->clear();
    Roll(now_ns, summary);
  }
  uint64_t Suppressed() const { return suppressed_; }

 private:
  void Roll(int64_t now_ns, std::string* summary) {
    if (!started_) {
      started_ = true;
      start_ns_ = now_ns;
      return;
    }
    if (now_ns - start_ns_ < kBindFailWindowNs) return;
    if (suppressed_ && summary) *summary = Summary(now_ns);
    n_ = 0;
    total_ = logged_ = suppressed_ = overflow_ = 0;
    start_ns_ = now_ns;
  }
  std::string Summary(int64_t now_ns) const {
    std::array<const Entry*, kBindFailHandles> top{};
    for (size_t i = 0; i < n_; ++i) top[i] = &e_[i];
    std::sort(top.begin(), top.begin() + n_, [](const Entry* a, const Entry* b) {
      return a->total != b->total ? a->total > b->total : a->handle < b->handle;
    });
    std::string s;
    char head[256];
    std::snprintf(head, sizeof(head),
                  "gta4-native-cause: point=required-binding-failed-summary window_s=%.1f total=%llu logged=%llu "
                  "suppressed=%llu handles=%zu overflow=%llu top=",
                  double(now_ns - start_ns_) / 1e9, (unsigned long long)total_, (unsigned long long)logged_,
                  (unsigned long long)suppressed_, n_, (unsigned long long)overflow_);
    s = head;
    for (size_t i = 0; i < n_ && i < 4; ++i) {
      char item[40];
      std::snprintf(item, sizeof(item), "%s%08X:%llu", i ? "," : "", top[i]->handle,
                    (unsigned long long)top[i]->total);
      s += item;
    }
    return s;
  }
  std::array<Entry, kBindFailHandles> e_{};
  size_t n_ = 0;
  bool started_ = false;
  int64_t start_ns_ = 0;
  uint64_t total_ = 0, logged_ = 0, suppressed_ = 0, overflow_ = 0;
};

}  // namespace quest_m32
