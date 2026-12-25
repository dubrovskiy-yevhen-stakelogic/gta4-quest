// HCH (hitch-1219): the persistent pipeline cache's file decisions, std only, so the host test
// (quest/xr/tests/xr_hitch_tests.cpp) covers the corrupt / foreign / oversize cases that graphics_system.cpp acts on.
//
// 1. The recipe file (<cache>.bin.recipes) header check, the same rule graphics_system.cpp LoadNativePipelineRecipes
//    always applied (schema 1, build identity, record size, count cap, payload size, XXH3 checksum), now with the reason
//    of a refusal so the startup line can say why the prewarm list was not used.
// 2. The checkpoint size cap. Before: 64 MB (kMaximumCheckpointBytes) while the load accepts 256 MB; a driver cache
//    past 64 MB silently stopped every later checkpoint - recipes included - so new content stayed cold on every
//    launch. With the fix (debug.gta4.pipe_cache_fix unset / 1) the checkpoint accepts what the load accepts (256 MB)
//    and an oversize skip is logged. Exact: what is stored is the driver's own cache data, the pipelines are the same.
#pragma once

#include <cstdint>

namespace quest_pipe_persist {

constexpr uint64_t kLoadCapBytes = 256ull * 1024ull * 1024ull;   // graphics_system.cpp kMaximumNativePipelineCacheFileSize
constexpr uint64_t kOldCheckpointCapBytes = 64ull * 1024ull * 1024ull;
constexpr uint64_t kRecipeFileCapBytes = 16ull * 1024ull * 1024ull;

inline uint64_t CheckpointCapBytes(bool fix_on) { return fix_on ? kLoadCapBytes : kOldCheckpointCapBytes; }

// Coalesce small changes to an already-persisted large driver cache
// during AUTO SW. Called on the writer only, never on the title thread.
// The generation stays dirty and the forced/stop paths always bypass this.
inline bool DeferPeriodic(bool automatic, bool boot, uint64_t bytes, uint64_t saved,
                          uint64_t generation, uint64_t previous, uint64_t now, uint64_t hz) {
  return automatic && !boot && bytes >= (32ull << 20) && saved != 0 &&
         generation > saved && generation - saved < 16 && hz && previous &&
         now > previous && (now - previous) / hz < 120;
}

enum Ckpt : uint32_t { kCkptOk = 0, kCkptEmpty, kCkptOversize };
inline Ckpt CheckpointVerdict(uint64_t size, uint64_t cap) {
  if (!size) return kCkptEmpty;
  if (size > cap) return kCkptOversize;
  return kCkptOk;
}
inline const char* CkptName(uint32_t v) {
  switch (v) {
    case kCkptOk: return "ok";
    case kCkptEmpty: return "empty";
    case kCkptOversize: return "oversize";
    default: return "?";
  }
}

// The on-disk header (graphics_system.cpp NativePipelineRecipeFileHeader: five u64).
struct RecipeHeader {
  uint64_t schema = 1;
  uint64_t build = 0;
  uint64_t record_size = 0;
  uint64_t count = 0;
  uint64_t checksum = 0;
};
static_assert(sizeof(RecipeHeader) == 40, "five u64");

enum Recipes : uint32_t {
  kRecOk = 0,
  kRecMissing,     // no file (first launch, or a new cache identity: driver / UUID change)
  kRecTooSmall,    // shorter than the header
  kRecTooBig,      // over kRecipeFileCapBytes
  kRecSchema,
  kRecBuild,       // another recipe build identity
  kRecRecordSize,  // another record layout
  kRecCount,       // more than the recipe cap
  kRecPayload,     // payload size != count * record size (truncated / appended)
  kRecChecksum,    // corrupt payload
  kRecCountN
};
inline const char* RecipesName(uint32_t v) {
  static const char* const k[kRecCountN] = {"ok",    "missing", "too-small", "too-big",  "schema",
                                            "build", "record-size", "count", "payload", "checksum"};
  return v < kRecCountN ? k[v] : "?";
}

// file_size: bytes of the whole file (header included). The checksum (XXH3 of the bytes after the header) is checked
// by CheckRecipeChecksum after this passed, so the caller hashes only a file whose shape is right.
inline Recipes CheckRecipeHeader(bool present, uint64_t file_size, const RecipeHeader& h, uint64_t want_build,
                                 uint64_t want_record_size, uint64_t max_records) {
  if (!present) return kRecMissing;
  if (file_size < sizeof(RecipeHeader)) return kRecTooSmall;
  if (file_size > kRecipeFileCapBytes) return kRecTooBig;
  if (h.schema != 1) return kRecSchema;
  if (h.build != want_build) return kRecBuild;
  if (h.record_size != want_record_size) return kRecRecordSize;
  if (h.count > max_records) return kRecCount;
  const uint64_t payload = file_size - sizeof(RecipeHeader);
  if (want_record_size == 0 || payload != h.count * want_record_size) return kRecPayload;
  return kRecOk;
}
inline Recipes CheckRecipeChecksum(Recipes header_verdict, uint64_t stored, uint64_t computed) {
  if (header_verdict != kRecOk) return header_verdict;
  return stored == computed ? kRecOk : kRecChecksum;
}

// debug.gta4.pipe_cache_fix: only "0" turns the fix off (the old behaviour: null caches for the nd_* / TAA / HiZ
// compute passes, the 64 MB checkpoint cap).
inline bool FixFromProp(int len, const char* text) { return !(len == 1 && text && text[0] == '0'); }

}  // namespace quest_pipe_persist
