// BSEED: the recipe load of graphics_system.cpp LoadNativePipelineRecipes, std only, so the host test
// (quest/xr/tests/xr_pipe_seed_tests.cpp) runs the very code the game runs:
//   LoadUserThenSeed: 1. the player's own <cache>.bin.recipes (as before), then 2. the bundled seed (APK asset
//   Resources/pipe_seed/pipeline_seed.recipes) only when the cvar gta4_quest_bundled_seed is on; both through
//   LoadRecipeImage (same header / checksum / record rules) and AdmitRecord (the per-record admit).
//   AdmitRecord: the caller's checks (variant bytes zeroed, quest_pvar::Load, Valid(), indexed_descriptors), then the
//   key: a new key is added under the cap kMaximumRecipes; a held key is a dupe, except (fixz-seed-1219 S3) a SEED
//   record whose key the USER's file holds with different bytes: the seed was baked for this build, so it takes the
//   user's record's place (its records entry and its replay slot: never a new entry, so the count cannot grow, and the
//   stale user record can no longer erase the key at replay by its old code hash). Identical bytes = dupe.
//   The seed is not re-baked per build, though: the user's displaced record is kept, and the replay falls back to it
//   when it rejects the seed's record (LeaveReplay), so a stale seed never costs a key.
// The header rule is quest_pipe_persist::CheckRecipeHeader + CheckRecipeChecksum, unchanged. The loop walks count
// records (== the old `offset < size` loop: the header check proved payload == count * record size).
#pragma once

#include <cstdint>
#include <cstring>
#include <optional>
#include <type_traits>
#include <vector>

#include "xr_pipe_persist_logic.h"

namespace quest_pipe_seed {

// What the per-record admit did with one record.
enum Admit : uint32_t {
  kAdded = 0,  // new key: into records and the replay list
  kDup,        // the key is held with these bytes, or held by this same file / already by the seed: the held one wins
  kRefused,    // the loader drops it (pvar Load refused, !Valid(), indexed_descriptors mismatch)
  kCapped,     // a new key while records are at kMaximumRecipes: this and every later record of the file are not added
  kReplaced,   // (seed only) the user's record for this key had other bytes: the seed's record took its place
};

// Which file a record came from.
enum Origin : uint8_t { kFromUser = 0, kFromSeed = 1 };

// What this load knows about one key it holds (the caller's index, keyed by the record's key).
struct Held {
  Origin origin = kFromUser;
  uint64_t replay_slot = 0;  // the record's index in the replay list (the list only grows during the load)
  uint64_t bytes = 0;        // hash of the admitted record's bytes (after the caller's checks normalised them)
};

struct FileStats {
  quest_pipe_persist::Recipes verdict = quest_pipe_persist::kRecMissing;
  uint64_t file_records = 0;  // header count of an accepted file (0 otherwise)
  uint64_t added = 0, dup = 0, refused = 0, capped = 0, replaced = 0;
};

// The header of a file image, read only when the image holds one (a shorter image: zeros, never read past size).
inline quest_pipe_persist::RecipeHeader ReadHeader(const uint8_t* data, uint64_t size, bool present) {
  quest_pipe_persist::RecipeHeader header{};
  if (present && data && size >= sizeof(header)) std::memcpy(&header, data, sizeof(header));
  return header;
}

// data/size: the whole file image (header included); present = the file was read. hash(ptr, n) = XXH3_64bits.
// admit(Record&) -> Admit. Returns the verdict and the per-record counts; an unaccepted file admits nothing.
template <class Record, class HashFn, class AdmitFn>
inline FileStats LoadRecipeImage(const uint8_t* data, uint64_t size, bool present, uint64_t want_build,
                                 uint64_t max_records, HashFn&& hash, AdmitFn&& admit) {
  static_assert(std::is_trivially_copyable_v<Record>, "records are raw memcpy on disk");
  FileStats s;
  const quest_pipe_persist::RecipeHeader header = ReadHeader(data, size, present);
  s.verdict = quest_pipe_persist::CheckRecipeHeader(present, size, header, want_build, sizeof(Record), max_records);
  if (s.verdict == quest_pipe_persist::kRecOk)
    s.verdict = quest_pipe_persist::CheckRecipeChecksum(s.verdict, header.checksum,
                                                        hash(data + sizeof(header), size - sizeof(header)));
  if (s.verdict != quest_pipe_persist::kRecOk) return s;
  s.file_records = header.count;
  for (uint64_t i = 0; i < header.count; ++i) {
    Record record{};
    std::memcpy(&record, data + sizeof(header) + i * sizeof(Record), sizeof(Record));
    switch (admit(record)) {
      case kAdded: ++s.added; break;
      case kDup: ++s.dup; break;
      case kRefused: ++s.refused; break;
      case kReplaced: ++s.replaced; break;
      default: s.capped = header.count - i; return s;
    }
  }
  return s;
}

// The insert step of a new key (after the record passed the loader's checks): the cap first (the live and replay
// paths' rule `records.size() < kMaximumRecipes`), then the key. inserted = records.emplace(...).second, evaluated
// only when not at the cap.
template <class EmplaceFn>
inline Admit InsertUnderCap(uint64_t records_now, uint64_t max_records, EmplaceFn&& emplace) {
  if (records_now >= max_records) return kCapped;
  return emplace() ? kAdded : kDup;
}

// The per-record admit of both files. Store (the caller's records map, replay list and this load's key index):
//   bool Prepare(Record&, Origin)       the loader's checks, which may normalise the record; false = refused
//   Held* Find(const Record&)           this load's entry for the record's key; nullptr = not held
//   uint64_t Size()                     records.size()
//   uint64_t ReplaySize()               replay.size() (the slot the next Add puts its record in)
//   bool Add(const Record&, const Held&)  records.emplace(key, recipe); when inserted: replay.push_back(record), index
//                                       key -> held; returns inserted
//   bool Replace(const Record&, const Held&)  the EXISTING records entry of the key takes the record's recipe (find +
//                                       assign, never an insert) and replay[held.replay_slot] (same key) the record;
//                                       the slot's old (player's) record is kept as the key's displaced record (the
//                                       replay's fallback, LeaveReplay); false = no such entry / slot (nothing changed)
// A held key is never capped: a dupe or a replace does not grow the records.
template <class Record, class HashFn, class Store>
inline Admit AdmitRecord(Record& record, Origin origin, uint64_t max_records, HashFn&& hash, Store& store) {
  if (!store.Prepare(record, origin)) return kRefused;
  const uint64_t bytes = hash(reinterpret_cast<const uint8_t*>(&record), sizeof(Record));
  if (Held* held = store.Find(record)) {
    if (origin != kFromSeed || held->origin != kFromUser || held->bytes == bytes) return kDup;
    if (!store.Replace(record, *held)) return kDup;
    held->origin = kFromSeed;  // the seed's first record for the key wins over its later ones
    held->bytes = bytes;
    return kReplaced;
  }
  const Held entry{origin, store.ReplaySize(), bytes};
  return InsertUnderCap(store.Size(), max_records, [&] { return store.Add(record, entry); });
}

struct LoadStats {
  FileStats user, seed;
};

// The whole load: the user's file, then (seed_on only; the seed is not even read otherwise) the bundled seed.
// read(Origin) -> std::optional<std::vector<uint8_t>>: the file image (ReadBinaryFile: nullopt = missing / empty).
template <class Record, class ReadFn, class HashFn, class Store>
inline LoadStats LoadUserThenSeed(bool seed_on, uint64_t want_build, uint64_t max_records, ReadFn&& read,
                                  HashFn&& hash, Store& store) {
  const auto load = [&](Origin origin) {
    const std::optional<std::vector<uint8_t>> bytes = read(origin);
    return LoadRecipeImage<Record>(bytes ? bytes->data() : nullptr, bytes ? bytes->size() : 0, bytes.has_value(),
                                   want_build, max_records, hash,
                                   [&](Record& record) { return AdmitRecord(record, origin, max_records, hash, store); });
  };
  LoadStats s;
  s.user = load(kFromUser);
  if (seed_on) s.seed = load(kFromSeed);
  return s;
}

// fixz-seed-1219 (a stale seed): the seed is a committed asset, not baked per build, and a record's code hash also
// follows launch-latched settings (LAMP FAST swaps the CXVS2 vertex SPIR-V), so a seed record can be stale for this run
// while the user's record it replaced at load is right. Store::Replace keeps that user record (displaced: key ->
// record). Every record leaving the replay list calls this (reject = the replay is about to erase it: code hash, device
// limits, variant drop): the seed key is taken out of seed_keys (counted once) and the displaced record with it; on a
// reject of a seed record with a displaced record, that record goes into slot (restored: the caller puts its recipe
// back into records and evaluates the slot again, now as a user record) instead of the key being erased.
// A fresh seed over a stale user record replays the seed's; a stale seed over a fresh user record replays the user's.
// (The game also passes reject for a key built live before the replay reached it: the user record back into records,
// which the checkpoint saves; the slot is erased there, not evaluated again.)
struct Leave {
  bool seed = false;      // the record came from the bundled seed (the seed_replay counters)
  bool restored = false;  // the user's displaced record took the slot: evaluate it again, do not erase the key
};
template <class Keys, class Displaced, class Record>
inline Leave LeaveReplay(Keys& seed_keys, Displaced& displaced, Record& slot, bool reject) {
  Leave out;
  out.seed = !seed_keys.empty() && seed_keys.erase(slot.key) != 0;
  if (!out.seed || displaced.empty()) return out;
  const auto found = displaced.find(slot.key);
  if (found == displaced.end()) return out;
  if (reject) {
    slot = found->second;
    out.restored = true;
  }
  displaced.erase(found);
  return out;
}

// gta4_quest_bundled_seed off, or the file was missing / refused: nothing is added (the path without a seed is unchanged).
inline const char* SeedVerdictName(bool enabled, quest_pipe_persist::Recipes verdict) {
  return enabled ? quest_pipe_persist::RecipesName(verdict) : "off";
}

}  // namespace quest_pipe_seed
