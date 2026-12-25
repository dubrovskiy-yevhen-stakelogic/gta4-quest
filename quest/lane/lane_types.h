// "lane foundation": the std-only types of the lane -- memo keys / values, the open-addressing memo, the census classes
// and its cursor, the lifetime cursor arithmetic. No renderer type, no include outside std: included at global scope by
// graphics_system.cpp (next to the other quest *_logic.h headers) and by the host test
// quest/lane/tests/lane_types_tests.cpp
// (bash quest/lane/tests/run_lane_tests.sh).
//
// The renderer glue (gta4_quest_lane bits, default 2) is quest/lane/lane_cvars.inc (cvars, latches, the GTA4LANE line),
// lane_lifetime.inc (bit 2), lane_facts.inc (bit 4), lane_writer.inc (bit 8; its std-only part is lane_writer_plan.h,
// which needs the A-full window types and therefore is not part of this header) and lane_census.inc (bit 1).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>

namespace quest_lane {

// gta4_quest_lane bits.
enum : uint32_t {
  kBitCensus = 1,          // census only (lane_census.inc)
  kBitLifetime = 2,        // recorder_done lifetime protocol (lane_lifetime.inc)
  kBitFacts = 4,           // intern-keyed worker facts live (lane_facts.inc)
  kBitShadowWriter = 8,    // record-keyed A-full writer in the shadow, compare only (lane_writer.inc)
  kBitMemberLane = 16,     // reserved for M2 (member lane): no effect in M1
  kBitNonMemberLane = 32,  // reserved for M3 (non-member lane): no effect in M1
  kBitsKnown = 63,
};

// ---- memo keys and values ----
// A key is compared as bytes (full-key compare on hit and on insert): every key type is trivially copyable,
// a whole number of 64-bit words and has no implicit padding (explicit pad fields, always zero).

// Material facts: a material intern id (QuestLeanMaterial::id, process-monotonic, never reused) plus the shader
// registry generation (Gta4NativeGraphicsSystem::shader_registry_generation_, bumped at every RegisterShader and
// at DestroyShaderResources): the shader handles of a material resolve to the same objects while it is unchanged.
struct LaneMatKey {
  uint64_t material_id = 0;
  uint32_t registry_gen = 0;
  uint32_t pad = 0;
};
static_assert(sizeof(LaneMatKey) == 16 && std::is_trivially_copyable_v<LaneMatKey>);

// LaneMatFacts::flags (pre-filters only: the plan roles are still decided per frame on the recorder).
enum : uint32_t {
  kMatWater = 1u << 0,      // PS water_surface (retain-lite: bound.has_water)
  kMatPs41 = 1u << 1,       // deferred_lighting_ps41 (kNdPs41Hash)
  kMatPs9 = 1u << 2,        // deferred_lighting ps9 (kNdGmPs9)
  kMatFogSet = 1u << 3,     // a forward-fog fold candidate PS (NdFogCandidatePs: own_bindings)
  kMatLaContrib = 1u << 4,  // a deferred_lighting PS (L-a contribution / mark pairs)
  kMatR4 = 1u << 5,         // the R4 relocation PS (= ps41)
  kMatTemporal = 1u << 6,   // reserved: a temporal composite PS (lean records never carry one)
  kMatLightRole = 1u << 7,  // reserved: light-role draws are never lean records (QuestLeanEligible)
  kMatVsTex = 1u << 8,      // the VS samples textures
  kMatPlanRole = 1u << 9,   // any recorder plan role above (ps41 / R4 / fog / la / ps9)
  kMatVsOnly = 1u << 10,    // no PS (atlas casters: shadowzdir_vs0)
};

// What a material resolves to on the render worker (identities only: never dereferenced by host code).
// `decl_hash` (not in the plan's list) is the declaration's content hash the run key's core hash reads.
struct LaneMatFacts {
  const void* vs = nullptr;
  const void* ps = nullptr;
  const void* decl = nullptr;
  uint32_t required_streams = 0;  // streams 0..maximum_stream of the declaration (0: none)
  uint32_t flags = 0;
  uint64_t vs_hash = 0, ps_hash = 0;
  uint64_t decl_hash = 0;
};
static_assert(std::is_trivially_copyable_v<LaneMatFacts>);

// Run-key facts: (targets, fixed, material) intern ids, the draw word (LaneDrawWord) and the context word
// (LaneCtxWord: the latches outside the interns that the facts read).
struct LaneCoreKey {
  uint64_t targets_id = 0, fixed_id = 0, material_id = 0;
  uint32_t draw_word = 0;
  uint32_t ctx = 0;
};
static_assert(sizeof(LaneCoreKey) == 32 && std::is_trivially_copyable_v<LaneCoreKey>);

struct LaneCoreFacts {
  uint64_t target = 0, core = 0;
  uint8_t family = 0, refuse = 0, afx_refuse = 0;
  uint8_t pad[5] = {};
};
static_assert(sizeof(LaneCoreFacts) == 24 && std::is_trivially_copyable_v<LaneCoreFacts>);

// The draw word: primitive type (bits 0-15), an index buffer is bound (16), primitive restart enabled (17), the
// record is a DrawPrimitive (18; else DrawIndexedPrimitive). Everything NdFactsOf's family / refusal reads from
// the draw itself.
constexpr uint32_t LaneDrawWord(uint32_t prim, bool has_index_buffer, bool restart, bool non_indexed) {
  return (prim & 0xFFFFu) | (has_index_buffer ? 1u << 16 : 0u) | (restart ? 1u << 17 : 0u) |
         (non_indexed ? 1u << 18 : 0u);
}
// The context word: the dyn_m0 latch (g_nd_afx_dyn_m0: A-full X admits a VS-only dyn_m0 draw; bit 0), the UCP
// canonicalization mode (bits 1-2) and the lane latch epoch (bits 8-31: bumped whenever any of these latches moved,
// so a key built under one latch never hits an entry of another).
constexpr uint32_t LaneCtxWord(bool dyn_m0, uint32_t ucp_mode, uint32_t epoch) {
  return (dyn_m0 ? 1u : 0u) | (ucp_mode & 3u) << 1 | (epoch & 0xFFFFFFu) << 8;
}

// ---- the memo ----
// The default key hash: the key's 64-bit words mixed (splitmix64 finalizer per word).
struct LaneKeyHasher {
  template <class K>
  uint64_t operator()(const K& key) const {
    static_assert(sizeof(K) % 8 == 0, "a lane key is whole 64-bit words");
    uint64_t h = 0x4C414E454B4559ull;  // "LANEKEY"
    const unsigned char* p = reinterpret_cast<const unsigned char*>(&key);
    for (size_t i = 0; i < sizeof(K); i += 8) {
      uint64_t w;
      std::memcpy(&w, p + i, 8);
      h ^= w + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
      h ^= h >> 30;
      h *= 0xBF58476D1CE4E5B9ull;
      h ^= h >> 27;
      h *= 0x94D049BB133111EBull;
      h ^= h >> 31;
    }
    return h;
  }
};

// Open addressing (linear probing over at most kProbe slots), full-key compare on every hit and on every insert,
// cleared in O(1) by a generation bump (RDR1 DUD style: an entry is live only when its tag is the memo's live tag).
// Inserts never leave a hole (a full probe window overwrites the home slot), so a lookup stops at the first dead
// slot. No allocation after construction: place the memo in static storage or allocate it once.
// Every member starts all-zero (the live tag is gen_ + 1, entry tag 0 = never live): a memo in static storage is
// zero-initialized (.bss, no file-backed pages) and its pages are touched only on use.
template <class K, class V, size_t N, class H = LaneKeyHasher>
class LaneMemo {
  static_assert(N >= 8 && (N & (N - 1)) == 0, "N is a power of two");
  static_assert(std::is_trivially_copyable_v<K> && std::is_trivially_copyable_v<V>);

 public:
  static constexpr uint32_t kProbe = 8;
  struct Entry {
    K key{};
    V value{};
    uint32_t gen = 0;  // the live tag it was stored under (0: never live)
  };

  // The value of `key`, or null.
  const V* Find(const K& key) {
    const size_t home = size_t(hasher_(key)) & (N - 1);
    const uint32_t live = Live();
    for (uint32_t i = 0; i < kProbe; ++i) {
      const Entry& e = entries_[(home + i) & (N - 1)];
      if (e.gen != live) break;
      if (Same(e.key, key)) {
        ++hits;
        return &e.value;
      }
    }
    ++misses;
    return nullptr;
  }
  // Stores `value` under `key` (replacing the entry of an equal key); returns the stored value.
  const V& Insert(const K& key, const V& value) {
    const size_t home = size_t(hasher_(key)) & (N - 1);
    const uint32_t live = Live();
    Entry* slot = nullptr;
    for (uint32_t i = 0; i < kProbe; ++i) {
      Entry& e = entries_[(home + i) & (N - 1)];
      if (e.gen != live || Same(e.key, key)) {
        slot = &e;
        break;
      }
    }
    if (!slot) {
      slot = &entries_[home];  // the probe window is full: the home slot goes (still no hole)
      ++evictions;
    }
    slot->key = key;
    slot->value = value;
    slot->gen = live;
    ++inserts;
    return slot->value;
  }
  // Every entry dead at once.
  void Clear() {
    ++clears;
    if (++gen_ == 0xFFFFFFFFu) {  // the live tag would wrap to 0: tags of 2^32 clears ago would come back to life
      for (Entry& e : entries_) e.gen = 0;
      gen_ = 0;
    }
  }
  // The live tag (1 after construction).
  uint32_t generation() const { return Live(); }
  // Host test only: jump the live tag (the wrap path of Clear without 2^32 clears).
  void TestSetGeneration(uint32_t gen) { gen_ = gen ? gen - 1 : 0; }
  size_t LiveCount() const {
    size_t n = 0;
    for (const Entry& e : entries_) n += e.gen == Live() ? 1 : 0;
    return n;
  }

  uint64_t hits = 0, misses = 0, inserts = 0, evictions = 0, clears = 0;

 private:
  static bool Same(const K& a, const K& b) { return std::memcmp(&a, &b, sizeof(K)) == 0; }
  uint32_t Live() const { return gen_ + 1; }  // gen_ < 0xFFFFFFFF always (Clear)
  std::array<Entry, N> entries_{};
  uint32_t gen_ = 0;
  H hasher_{};
};

// ---- census ----
enum LaneClass : uint8_t {
  kClsMemberPlaced,       // placed by the real A-full writer at slot q >= 1 (M2: a tail member)
  kClsHead,               // slot 0 of a window (known one record late: the next record linked)
  kClsNonMemberEligible,  // a lean record no exclusion below applies to (M3)
  // Exclusions (the first that applies).
  kClsUp,          // DrawPrimitiveUP (old path)
  kClsNotLean,     // an old-path draw not excluded below
  kClsTemporal,    // a temporal instance (old path)
  kClsLightRole,   // a light-role draw (old path)
  kClsTrace,       // fire / TV / phone / bulb / GPU-pass envelope (old path)
  kClsPlanRole,    // a recorder plan-role PS (LaneMatFacts kMatPlanRole)
  kClsTopo,        // a lean DrawPrimitive (M4)
  kClsAtlas,       // a VS-only lean record (shadow atlas caster, M4), incl. the ones C1w dropped
  kClsRefl,        // reserved: reflection captures are scoped on the recorder (M4); 0 in M1
  kClsDynTexset,   // a transient (never interned) texture set
  kClsVolatile,    // a volatile stream set (guest-locked / null capture)
  kClsDiagFrame,   // an audited / compare-mode record (diagnostic scaffolding)
  kClsForeignFrame,  // a frame assembled without the pipelined recorder
  kClsCount
};
inline constexpr std::array<const char*, kClsCount> kClassNames{
    "mem", "head", "nonmem", "up", "notlean", "temporal", "light", "trace", "plan",
    "topo", "atlas", "refl", "dyntex", "volatile", "diag", "foreign"};
// Lane share buckets of the later milestones: M2 members, M3 non-members, M4 the classes it extends to.
constexpr bool LaneIsM2(uint8_t c) { return c == kClsMemberPlaced; }
constexpr bool LaneIsM3(uint8_t c) { return c == kClsNonMemberEligible; }
constexpr bool LaneIsM4(uint8_t c) {
  return c == kClsAtlas || c == kClsRefl || c == kClsTopo || c == kClsLightRole;
}
// A record a lane (M2 or M3) would take: no command, not expanded.
constexpr bool LaneIsLane(uint8_t c) { return LaneIsM2(c) || LaneIsM3(c); }

struct LaneCensusCounts {
  std::array<uint64_t, kClsCount> cls{};
  uint64_t lean_records = 0;  // lean records fed (each lands in exactly one class), C1w-dropped ones included
  uint64_t dropped = 0;       // ... of which C1w dropped (class atlas; the real writer never saw them)
  uint64_t old_draws = 0;     // old-path draws fed
  uint64_t mask_breaks = 0;   // a lane record whose successor (expanded, masks valid) would lose its masks
  uint64_t head_late = 0;     // records turned into heads one record late
  // Fed independently of the classes: the records the worker's spans carried
  // (QuestLeanBeginSpan) and the ones QuestLeanExpandRecord failed (never fed to a class).
  uint64_t span_records = 0, exp_fail = 0;
  uint64_t Total() const {
    uint64_t n = 0;
    for (uint64_t v : cls) n += v;
    return n;
  }
  // Every record a span carried landed in exactly one class or failed its expansion (a lost record breaks it).
  bool SumOk() const { return lean_records + exp_fail == span_records && Total() == lean_records + old_draws; }
};

// The worker's census cursor over lean records in expansion order: the class of record r is final only when
// r + 1 arrived (r + 1 may name r as its window's head), and the nd_masks break of the pair (r - 1, r) needs both
// classes final. Feed every lean record the real A-full writer saw (its tentative class, whether the real writer's
// step for it made the previous draw a head, its frame << 32 | record id, whether its own NdCmd masks are valid),
// FeedDropped every record C1w dropped (the writer never saw it: it is counted at once and never becomes `b`, so a
// following q-1 placement names the record the writer saw last), FeedOld every old-path draw (breaks the record
// chain), Flush at a frame end. A dropped record never pairs for a mask break: its own masks matter to nobody, and
// the next record's id is not b.id + 1.
struct LaneCensusCursor {
  struct Rec {
    bool live = false;
    uint8_t cls = kClsCount;
    uint64_t id = 0;
    bool masks_valid = false;
  };
  Rec a, b;  // a = r - 2 (final), b = r - 1 (tentative until the next record)

  void Feed(LaneCensusCounts& c, uint8_t cls, bool head_of_previous, uint64_t id, bool masks_valid) {
    if (head_of_previous && b.live && b.cls != kClsHead) {
      b.cls = kClsHead;
      ++c.head_late;
    }
    Commit(c);
    a = b;
    b = Rec{true, cls, id, masks_valid};
  }
  void FeedDropped(LaneCensusCounts& c, uint8_t cls) {
    ++c.cls[cls < kClsCount ? cls : kClsAtlas];
    ++c.lean_records;
    ++c.dropped;
  }
  void FeedOld(LaneCensusCounts& c, uint8_t cls) {
    Flush(c);
    ++c.cls[cls < kClsCount ? cls : kClsNotLean];
    ++c.old_draws;
  }
  void Flush(LaneCensusCounts& c) {
    Commit(c);
    a = Rec{};
    b = Rec{};
  }

 private:
  // b's class is final: count it and the break of the pair (a, b).
  void Commit(LaneCensusCounts& c) {
    if (!b.live) return;
    ++c.cls[b.cls < kClsCount ? b.cls : kClsNonMemberEligible];
    ++c.lean_records;
    const uint32_t record = uint32_t(b.id);
    if (a.live && LaneIsLane(a.cls) && !LaneIsLane(b.cls) && b.masks_valid && record != 0 && b.id == a.id + 1)
      ++c.mask_breaks;
  }
};

// ---- lifetime ----
// The lean frame every reader of a frame's arena slot and interned objects passed: the older (by int32 serial
// difference, the producer's rule) of the worker's and the recorder's cursors. A cursor of 0 means "nothing passed
// yet" (not "no reader"): until both readers finished a lean frame nothing is released. Lean frames are numbered
// from 1 and the first kQuestLeanArenaSlots frames open on empty slots (arena.frame 0), so the startup only waits
// for the recorder's first lean frame (lane_types_tests: the startup simulation).
constexpr uint32_t LaneDone(uint32_t worker_done, uint32_t recorder_done) {
  if (!recorder_done || !worker_done) return 0;
  return int32_t(worker_done - recorder_done) <= 0 ? worker_done : recorder_done;
}
// Slots a producer frame `frame` sees in use when readers passed `done` (the frames (done, frame]).
constexpr uint32_t LaneSlotsInUse(uint32_t frame, uint32_t done) {
  if (!done) return 0;
  const int32_t d = int32_t(frame - done);
  return d > 0 ? uint32_t(d) : 0u;
}

// ---- small helpers ----
// FNV-1a over bytes (the shadow writer's window-bytes hash; sampled check-frame placements only).
inline uint64_t LaneBytesHash(uint64_t h, const void* data, size_t n) {
  const unsigned char* p = static_cast<const unsigned char*>(data);
  if (!h) h = 0xCBF29CE484222325ull;
  for (size_t i = 0; i < n; ++i) {
    h ^= p[i];
    h *= 0x100000001B3ull;
  }
  return h;
}
// A check frame of period N (odd, >= 1; 0 = never).
constexpr bool LaneCheckFrame(uint64_t frame, uint32_t period) { return period && frame % period == 0; }

}  // namespace quest_lane
