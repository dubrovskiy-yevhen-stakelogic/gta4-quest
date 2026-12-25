// PRECOMP S1: the driver pipeline cache file's safety decisions, std only, so the host test
// (quest/xr/tests/xr_pipe_file_tests.cpp, run_xr_pipe_file_tests.sh with mutants) runs the code graphics_system.cpp
// runs.
//
// 1. The .sum sidecar (<bin>.sum, 40 bytes): {magic 'GQPS', version 1, body_len, XXH3_64(body), 0, XXH3_64 of the 32
//    bytes before it}. The driver gets the .bin only when its length and hash match the sum (the Vulkan header check of
//    pipeline_cache_file.h stays as well: a foreign header is refused before the sum is even looked at). A truncated or
//    garbled body behind a valid header is outside the Vulkan spec (the driver may crash), so it must never reach it.
//    Write order (WriteCacheWithSum in graphics_system.cpp): temp bin -> fsync -> temp sum -> fsync -> rename sum ->
//    rename bin -> fsync(dir). A crash between the renames leaves the NEW sum next to the OLD bin: a mismatch, refused
//    (one cold start, never a corrupt blob given to the driver). A sidecar, not a footer: an older APK reads the same
//    .bin unchanged (downgrade-safe). Migration: a .bin with NO sum (written by a build before this one) is accepted
//    under the boot marker below; the next checkpoint writes its sum. An older APK's checkpoint rewrites the .bin and
//    leaves our sum stale; the mtimes tell that case from a crash between the renames (our temp bin is written before
//    our temp sum and rename keeps the mtime, so OUR bin is never newer than OUR sum; a bin newer than its sum was
//    written by a writer that knows no sums): migrated under the boot marker, refused otherwise.
// 2. The boot marker and the crash guard (only real crashes count, the new risk goes first, the downgrade is sticky).
//    <bin>.boot ("gta4 pipe boot strikes=N") is written (fsync) before the cache is created on every persistent start
//    and removed once the start is proven (BootCleared; and at a clean Stop). While it is up the boot window is armed:
//    a fatal signal (graphics_system.cpp: SIGSEGV / SIGILL through rex's exception handler when no guest-memory handler
//    took the fault, SIGABRT / SIGBUS / SIGFPE / SIGTRAP through chained handlers) writes <bin>.crash. A start that
//    finds the marker WITHOUT the crash flag was killed (force-stop, adb install, Horizon quit = SIGKILL): not a dead
//    boot, the count stays. With the flag, one more consecutive crashed boot:
//      1      SAFE: no new risk - BACKGROUND (OFF stays OFF), one compile worker, no shipped blob, no bundled seed. The
//             user's .bin and recipes are kept. SAFE is sticky: <bin>.safe names the APK install (Resources/.stamp =
//             versionCode:lastUpdateTime) and holds until another install (a proven SAFE start must not bring the
//             risk back: 3 crashes per good boot, forever).
//      2      also the .bin is not given to the driver: set aside as <bin>.bad, the start is EMPTY
//      >= 3   also the recipes (<bin>.recipes set aside as .recipes.bad)
//    A set-aside never overwrites an existing .bad (the first copy is the player's original; a later suspect is
//    removed). A marker older than the .bin (an older build's checkpoint since: our own checkpoints inside the window
//    rewrite the marker after the .bin) is stale: ignored.
// 3. Stale temp files (B1 1.5): <bin>[.recipes|.sum|.boot|.meta|.safe].<32 hex>.tmp left by a killed writer; removed
//    at init, before this process's writer exists (so every match is stale).
// 4. The startup verdict and its text (B1 1.6): "not read" (above the cap / read error) apart from "foreign header".
// 5. (S6) The shipped blob pick: an APK asset blob is used only when its file name names this device's exact identity.
// 6. The recipes of an older identity: when this identity has no .recipes (a new driver after an OTA changes the file
//    name), the newest pipelines-v<abi>-*.bin.recipes of the same title folder is loaded (recipes do not depend on the
//    driver; the replay's code-hash check erases stale records).
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace quest_pipe_file {

// ---- 1. the .sum sidecar ------------------------------------------------------------------------------------------
constexpr uint32_t kSumMagic = 0x53505147u;  // "GQPS" little-endian
constexpr uint32_t kSumVersion = 1;
struct Sum {
  uint32_t magic = kSumMagic;
  uint32_t version = kSumVersion;
  uint64_t body_len = 0;
  uint64_t body_hash = 0;
  uint64_t reserved = 0;
  uint64_t self = 0;  // hash of the 32 bytes above
};
static_assert(sizeof(Sum) == 40, "the on-disk sum is 40 bytes");

// hash(ptr, n) -> uint64_t (XXH3_64bits in the game).
template <class HashFn>
inline Sum MakeSum(const uint8_t* body, uint64_t len, HashFn&& hash) {
  Sum s;
  s.body_len = len;
  s.body_hash = hash(body, len);
  s.self = hash(reinterpret_cast<const uint8_t*>(&s), offsetof(Sum, self));
  return s;
}

enum SumCheck : uint32_t {
  kSumOk = 0,
  kSumMissing,   // no sidecar (a build before PRECOMP wrote the .bin): the migration case
  kSumBad,       // a sidecar that is not one of ours (size / magic / version / self hash)
  kSumMismatch,  // a valid sidecar for another body (length or hash): truncated / garbled / crash between renames
};
inline const char* SumName(uint32_t v) {
  switch (v) {
    case kSumOk: return "ok";
    case kSumMissing: return "missing";
    case kSumBad: return "bad";
    case kSumMismatch: return "mismatch";
    default: return "?";
  }
}

// sum_present: the sidecar file was read (sum_size its bytes); body: the .bin as read.
template <class HashFn>
inline SumCheck CheckSum(bool sum_present, const uint8_t* sum_bytes, uint64_t sum_size, const uint8_t* body,
                         uint64_t body_len, HashFn&& hash) {
  if (!sum_present) return kSumMissing;
  if (!sum_bytes || sum_size != sizeof(Sum)) return kSumBad;
  Sum s;
  std::memcpy(&s, sum_bytes, sizeof(Sum));
  if (s.magic != kSumMagic || s.version != kSumVersion) return kSumBad;
  if (s.self != hash(sum_bytes, offsetof(Sum, self))) return kSumBad;
  if (s.body_len != body_len) return kSumMismatch;
  if (s.body_hash != hash(body, body_len)) return kSumMismatch;
  return kSumOk;
}

// ---- 2. the boot marker and the crash guard ----------------------------------------------------------------------
constexpr uint32_t kSafeStrikes = 1;
constexpr uint32_t kDropBinStrikes = 2;
constexpr uint32_t kDropRecipesStrikes = 3;
constexpr uint32_t kMaxStrikes = 9;  // the stored count saturates (a marker can never overflow)

// The marker's text and its parse. A marker that does not parse counts 0 strikes (its crash flag still counts one).
inline std::string BootText(uint32_t strikes) { return "gta4 pipe boot strikes=" + std::to_string(strikes) + "\n"; }
inline uint32_t ParseBoot(const std::string& text) {
  const char* const kKey = "strikes=";
  const size_t at = text.find(kKey);
  if (at == std::string::npos) return 0;
  uint32_t v = 0;
  for (size_t i = at + std::strlen(kKey); i < text.size() && text[i] >= '0' && text[i] <= '9'; ++i) {
    v = v * 10 + uint32_t(text[i] - '0');
    if (v > kMaxStrikes) return kMaxStrikes;
  }
  return v;
}

// The sticky SAFE marker <bin>.safe. install: the APK install stamp (Resources/.stamp; "" when there is none).
inline std::string SafeText(const std::string& install) { return "gta4 pipe safe install=" + install + "\n"; }
inline bool SafeSticky(bool present, const std::string& text, const std::string& install) {
  return present && text == SafeText(install);
}

// The marker is stale when the .bin was written after it and after its crash flag: our own checkpoints inside the
// window rewrite the marker after the .bin, so only another build's checkpoint makes the .bin newer (mtimes in ns;
// equal = not stale).
inline bool MarkerStale(bool bin_present, int64_t bin_mtime, bool marker_present, int64_t marker_mtime,
                        bool crash_present, int64_t crash_mtime) {
  if (!bin_present || !marker_present) return false;
  const int64_t newest = crash_present && crash_mtime > marker_mtime ? crash_mtime : marker_mtime;
  return bin_mtime > newest;
}

struct Boot {
  uint32_t strikes = 0;       // consecutive crashed boots (the count this start writes into its marker)
  bool crashed = false;       // the last start crashed inside its boot window (the crash flag)
  bool stale = false;         // the marker was ignored (MarkerStale)
  bool safe = false;          // SAFE this launch: BACKGROUND, one worker, no shipped blob, no bundled seed
  bool write_safe = false;    // make SAFE sticky now (<bin>.safe for this install)
  bool drop_bin = false;      // set <bin> aside, start empty
  bool drop_recipes = false;  // also set <bin>.recipes aside
};
// marker_present: <bin>.boot exists (marker_strikes = ParseBoot of it); crashed: <bin>.crash exists; stale:
// MarkerStale; sticky: SafeSticky. A killed start (marker, no crash flag) keeps the count and drops nothing; the drops
// act on a fresh crash only (a killed start after a drop must not drop the rebuilt files again).
inline Boot BootStart(bool marker_present, uint32_t marker_strikes, bool crashed, bool stale, bool sticky) {
  Boot b;
  if (stale) {
    marker_present = false;
    crashed = false;
  }
  b.stale = stale;
  b.crashed = crashed;
  const uint32_t base = marker_present ? (marker_strikes > kMaxStrikes ? kMaxStrikes : marker_strikes) : 0;
  b.strikes = crashed ? (base + 1 > kMaxStrikes ? kMaxStrikes : base + 1) : base;
  b.safe = sticky || b.strikes >= kSafeStrikes;
  b.write_safe = b.safe && !sticky;
  b.drop_bin = crashed && b.strikes >= kDropBinStrikes;
  b.drop_recipes = crashed && b.strikes >= kDropRecipesStrikes;
  return b;
}

// A set-aside (<file> -> <file>.bad): rename when there is no .bad yet; with one, the first copy stays and the live
// file is removed.
enum Aside : uint32_t { kAsideRename = 0, kAsideRemove };
inline Aside AsideAction(bool bad_exists) { return bad_exists ? kAsideRemove : kAsideRename; }

// The crash flag's text (written from a signal handler: graphics_system.cpp formats it without allocation).
inline bool ParseCrash(const std::string& text, int* signal) {
  const char* const kKey = "gta4 pipe crash signal=";
  if (text.compare(0, std::strlen(kKey), kKey) != 0) return false;
  int v = 0;
  size_t i = std::strlen(kKey);
  if (i >= text.size() || text[i] < '0' || text[i] > '9') return false;
  for (; i < text.size() && text[i] >= '0' && text[i] <= '9' && v < 1000; ++i) v = v * 10 + (text[i] - '0');
  if (signal) *signal = v;
  return true;
}

// The marker is removed once the start is proven: 300 title presents and a saved checkpoint (the crash window of
// vkGetPipelineCacheData on a bad cache). A start with nothing new to save (dirty = false: no compile, no merge since
// the load; no checkpoint will come) is proven by 300 presents and 20 s; one with unsaved work whose checkpoint never
// comes by 300 presents and 120 s. (Two short sessions in a row - a RESTART row changed, a quick force-stop - must not
// cost the player the cache: 20 s, not 120 s, for the common warm start.)
constexpr uint64_t kProvenPresents = 300;
constexpr uint64_t kProvenCleanMs = 20000;
constexpr uint64_t kProvenFallbackMs = 120000;
inline bool BootCleared(uint64_t presents, uint64_t saved_checkpoints, uint64_t ms_since_start, bool dirty) {
  return presents >= kProvenPresents &&
         (saved_checkpoints > 0 || ms_since_start >= (dirty ? kProvenFallbackMs : kProvenCleanMs));
}

// ---- 3. stale temp files ------------------------------------------------------------------------------------------
// name: a file name in the cache directory; bin: the .bin's file name. Ours = bin + optional ".recipes" / ".sum" /
// ".boot" / ".meta" / ".safe" + "." + 32 lower-case hex + ".tmp" (graphics_system.cpp WriteNativeCacheAtomically's
// pattern).
inline bool IsOurTmp(const std::string& name, const std::string& bin) {
  if (bin.empty() || name.size() <= bin.size() || name.compare(0, bin.size(), bin) != 0) return false;
  std::string rest = name.substr(bin.size());
  for (const char* side : {".recipes", ".sum", ".boot", ".meta", ".safe"}) {
    const size_t n = std::strlen(side);
    if (rest.size() > n && rest.compare(0, n, side) == 0 && rest[n] == '.') {
      rest = rest.substr(n);
      break;
    }
  }
  if (rest.size() != 1 + 32 + 4 || rest[0] != '.' || rest.compare(33, 4, ".tmp") != 0) return false;
  for (size_t i = 1; i < 33; ++i) {
    const char c = rest[i];
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
  }
  return true;
}

// ---- 4. the startup verdict ---------------------------------------------------------------------------------------
enum Start : uint32_t {
  kStartLoaded = 0,     // the driver got the stored data (sum ok)
  kStartMigrated,       // the driver got a .bin without a sum (older build's file; the next checkpoint writes the sum)
  kStartMigratedNewer,  // the driver got a .bin newer than its stale sum (an older build's checkpoint since ours)
  kStartNoFile,         // nothing stored (first launch / new identity / memory only)
  kStartNotRead,        // a file exists but was not read (above the 256 MB cap, read error, empty)
  kStartForeign,        // the Vulkan header names another device / driver
  kStartSumBad,         // the sidecar is not ours
  kStartSumMismatch,    // the sidecar names another body
  kStartCrashGuard,     // two consecutive boots crashed: .bin set aside
  kStartDriverRejected, // vkCreatePipelineCache refused the data; the retry started empty
  kStartCount
};
inline const char* StartText(uint32_t v) {
  static const char* const k[kStartCount] = {
      "LOADED",
      "LOADED (no sum: migrated once)",
      "LOADED (bin newer than its sum: an older build's checkpoint, migrated)",
      "EMPTY (no file)",
      "EMPTY (file not read: size cap / read error)",
      "EMPTY (file ignored: incompatible header)",
      "EMPTY (sum bad)",
      "EMPTY (sum mismatch)",
      "EMPTY (crash guard: 2 boots crashed, .bin set aside)",
      "EMPTY (driver rejected the stored data)",
  };
  return v < kStartCount ? k[v] : "?";
}
inline bool StartGivesData(Start v) { return v == kStartLoaded || v == kStartMigrated || v == kStartMigratedNewer; }

// The decision before vkCreatePipelineCache. file_exists: the path exists (std::filesystem); read: ReadBinaryFile
// returned bytes; header_ok: ValidateNativePipelineCacheData; sum: CheckSum (only consulted for a read, valid header);
// bin_newer: the .bin's mtime is later than the .sum's (only consulted for a mismatch).
inline Start DecideStart(bool file_exists, bool read, bool header_ok, SumCheck sum, bool bin_newer, const Boot& boot) {
  if (!file_exists) return kStartNoFile;
  if (boot.drop_bin) return kStartCrashGuard;
  if (!read) return kStartNotRead;
  if (!header_ok) return kStartForeign;
  switch (sum) {
    case kSumOk: return kStartLoaded;
    case kSumMissing: return kStartMigrated;
    case kSumBad: return kStartSumBad;
    default: return bin_newer ? kStartMigratedNewer : kStartSumMismatch;
  }
}

// ---- 5. (S6) the shipped blob -------------------------------------------------------------------------------------
// An APK asset blob (quest/assets/pipe_seed/blob/<name>.bin, staged by quest/tools/pipeseed/bake_blob.sh) is named
// after the identity part of the device's cache file name: "<vendor 4 hex>-<device 4+ hex>-drv<driver 8 hex>-<uuid 32
// hex>" (pipeline_cache_file.h GetNativePipelineCachePath without "pipelines-v<abi>-api<api>-" and ".bin"). The renderer
// ABI and the api version are in the asset DIRECTORY name check of bake_blob.sh, not here (the asset dir is per build).
inline std::string IdentityName(uint32_t vendor, uint32_t device, uint32_t driver, const uint8_t uuid[16]) {
  char text[96];
  int n = std::snprintf(text, sizeof text, "%04x-%04x-drv%08x-", vendor, device, driver);
  for (int i = 0; i < 16 && n > 0 && n + 2 < int(sizeof text); ++i) n += std::snprintf(text + n, sizeof text - n, "%02x", uuid[i]);
  return text;
}
// names: the blob files present (e.g. "5143-43050b00-drv80345009-6cc6...0000.bin"). Returns the index of the exact
// match, -1 = none (every other identity: a foreign device / driver build, never given to the driver).
inline int PickBlob(const std::string& identity, const std::vector<std::string>& names) {
  if (identity.empty()) return -1;
  const std::string want = identity + ".bin";
  for (size_t i = 0; i < names.size(); ++i)
    if (names[i] == want) return int(i);
  return -1;
}
// How the start used a shipped blob (the "cache seed blob:" line).
enum Blob : uint32_t { kBlobNone = 0, kBlobOff, kBlobUsed, kBlobMerged, kBlobForeign, kBlobSumBad, kBlobAlready, kBlobCount };
inline const char* BlobName(uint32_t v) {
  static const char* const k[kBlobCount] = {"none", "off", "used", "merged", "foreign", "sum-bad", "already"};
  return v < kBlobCount ? k[v] : "?";
}
// picked: PickBlob found the name; sum_ok: its .sum checked kSumOk (a missing sum is refused: the bake tool always
// writes one); header_ok: its Vulkan header names this device (the name could lie); user_data: the player's own .bin
// goes to the driver (StartGivesData); already: <bin>.meta names this blob's hash (merged into the player's cache by an
// earlier start: the checkpoints since then hold the union).
inline Blob DecideBlob(bool enabled, bool picked, bool sum_ok, bool header_ok, bool user_data, bool already) {
  if (!enabled) return kBlobOff;
  if (!picked) return kBlobNone;
  if (!sum_ok) return kBlobSumBad;
  if (!header_ok) return kBlobForeign;
  if (!user_data) return kBlobUsed;  // the blob is the initial data
  return already ? kBlobAlready : kBlobMerged;
}

// ---- 6. the recipes of an older identity -------------------------------------------------------------------------
// bin_name: this identity's .bin file name ("pipelines-v<abi>-api...-<uuid>.bin"). The family: the same "pipelines-v<abi>-"
// prefix ("" = not our form: no fallback).
inline std::string RecipesFamily(const std::string& bin_name) {
  const std::string kHead = "pipelines-v";
  if (bin_name.compare(0, kHead.size(), kHead) != 0) return "";
  size_t i = kHead.size();
  const size_t digits = i;
  while (i < bin_name.size() && bin_name[i] >= '0' && bin_name[i] <= '9') ++i;
  if (i == digits || i >= bin_name.size() || bin_name[i] != '-') return "";
  return bin_name.substr(0, i + 1);
}
struct NamedFile {
  std::string name;
  int64_t mtime = 0;  // ns
};
// files: the title folder's entries. Returns the newest other "<family>*.bin.recipes" (never this identity's own name,
// never a .bad / temp / other side file; a tie on mtime: the greater name), -1 = none.
inline int PickRecipesFallback(const std::string& bin_name, const std::vector<NamedFile>& files) {
  const std::string family = RecipesFamily(bin_name);
  if (family.empty()) return -1;
  const std::string own = bin_name + ".recipes";
  const std::string kTail = ".bin.recipes";
  int best = -1;
  for (size_t i = 0; i < files.size(); ++i) {
    const std::string& n = files[i].name;
    if (n == own || n.size() <= family.size() + kTail.size()) continue;
    if (n.compare(0, family.size(), family) != 0 || n.compare(n.size() - kTail.size(), kTail.size(), kTail) != 0) continue;
    if (best < 0 || files[i].mtime > files[size_t(best)].mtime ||
        (files[i].mtime == files[size_t(best)].mtime && n > files[size_t(best)].name))
      best = int(i);
  }
  return best;
}

}  // namespace quest_pipe_file
