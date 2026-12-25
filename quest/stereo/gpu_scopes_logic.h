// The std-only part of the gpu scopes table options in quest_stereo::gputime (stereo_tape.cpp). All of it is
// used only when one of the props below is set; unset, gputime::Report prints the old table byte for byte (old
// code path).
//
//   debug.gta4.gpu_scopes_rows N     rows printed per table, 1..160 (the old table prints 48)
//   debug.gta4.gpu_scopes_hostkey 1  (gpu_scopes 2 only, where host labels exist) a host-pass label names the
//                                    scope that is open when NoteHostPass runs (the host pass itself) instead
//                                    of the next scope (old behaviour, ST WBeginRendering); a note outside any
//                                    scope names the open gap interval ("~after ..."), never the next scope
//   debug.gta4.gpu_scopes_merge 1    the key's "  ps A + B +N" suffix becomes "  ps* <tags>": the class tags
//                                    of the scope's two most used pixel shaders (one pass = one row)
//   debug.gta4.gpu_scopes_file N     1..16: each table, all keys, also into <files>/gpu_scopes_<tab % N>.txt
//
// Any of them set = table format 2: the header line gets
// " fmt=2 tab=K rows=R keys=M labels=L merge=0|1 mixed=N chunk=C" after the old text (labels: none =
// gpu_scopes 1, next = old attribution, cur = hostkey; mixed: frames of the window recorded in another
// hostkey / merge mode than the window's first frame, the parser drops such a table; chunk: kChunk, 0 in the
// file form), a key longer than C bytes continues on "gpu+ i/n <bytes>" lines (logcat cuts a line near
// 1066 bytes), and the table ends with "gpu scopes end tab=K", so a parser rejoins the parts in order and can
// check that a table is complete (rows lines = min(R, M), every part, the end line).
// hostkey / merge are latched per frame (kModeHostkey / kModeMerge in gputime::Slot::mode).
// Parser: quest/tools/m28/gpu_bench_lines.py (gpu_tables). Host test: quest/stereo/tests/gpu_scopes_tests.cpp.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace quest_gpuscopes {

constexpr int kOldRows = 48;      // the old table (ST gputime::Report)
constexpr int kMaxRows = 160;
constexpr int kMaxFiles = 16;
constexpr size_t kChunk = 900;    // key bytes per logcat line (+ ~40 bytes of row text, < 1000)

// debug.gta4.gpu_scopes_rows: 0 = unset (old table), else clamped 1..160.
inline int ParseRows(const char* text, int len) {
  if (len <= 0 || !text || !text[0]) return 0;
  const int v = std::atoi(text);
  return v <= 0 ? 0 : std::min(v, kMaxRows);
}
// debug.gta4.gpu_scopes_file: 0 = off, else clamped 1..16 (rotation).
inline int ParseFiles(const char* text, int len) {
  if (len <= 0 || !text || !text[0]) return 0;
  const int v = std::atoi(text);
  return v <= 0 ? 0 : std::min(v, kMaxFiles);
}
inline bool ParseFlag(const char* text, int len) { return len > 0 && text && text[0] == '1'; }

// Frame mode bits (gputime::Slot::mode, latched at gputime::BeginFrame).
constexpr uint8_t kModeHostkey = 1, kModeMerge = 2;
inline uint8_t ModeBits(bool hostkey, bool merge) {
  return uint8_t((hostkey ? kModeHostkey : 0) | (merge ? kModeMerge : 0));
}

// What a host-pass label does in hostkey mode. It is never deferred to the next scope (a note after a copy
// outside any rendering, e.g. e9-pay in NdBcrPay, would name the next game scope):
//   kApply  inside a timed scope: the open scope (the host pass, or a game scope the op was noted inside; the
//           parser tells them apart by draws per execution);
//   kGap    outside any scope: the open interval, a "~after ..." / "~frame start" gap (class gap);
//   kDrop   the scope was dead-skipped (nothing timed) or is open but not timed.
enum class HostkeyTarget { kApply, kGap, kDrop };
inline HostkeyTarget HostkeyFor(bool in_scope, bool timed, bool dead_skip) {
  if (dead_skip) return HostkeyTarget::kDrop;
  if (in_scope) return timed ? HostkeyTarget::kApply : HostkeyTarget::kDrop;
  return HostkeyTarget::kGap;
}
// The key after applying `label` to the open scope's key (a repeated label is not appended twice).
inline std::string WithLabel(const std::string& key, const std::string& label) {
  const std::string tag = " [" + label + "]";
  if (key.find(tag) != std::string::npos) return key;
  return key + tag;
}
// kGap: the open interval's key gets the label only when it is a gap ("~..."); else nothing.
inline bool GapLabel(std::string& key, const std::string& label) {
  if (key.empty() || key[0] != '~') return false;
  key = WithLabel(key, label);
  return true;
}

// The window's mode: the first collected frame's; a later frame in another mode counts as mixed.
struct WindowMode {
  uint8_t mode = 0;
  uint64_t mixed = 0;
  void Note(uint8_t frame_mode, bool first) {
    if (first) {
      mode = frame_mode;
      mixed = 0;
    } else if (frame_mode != mode) {
      ++mixed;
    }
  }
};

// Merge mode suffix: the class tags of the two most used pixel shaders (the old key's two names; the same
// sort as the old suffix), in a fixed order. The parser's cat_of reads "deferred_lighting" / "postfx" in the
// PS part and "shadow" anywhere in the key, so the classes of a merged row equal those of its old variants.
template <typename Vec>  // std::vector<std::pair<const char*, uint32_t>> (name, draws); sorted in place
std::string MergeSuffix(Vec& ps) {
  std::sort(ps.begin(), ps.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
  static constexpr const char* kTags[] = {"deferred_lighting", "postfx", "shadow"};
  bool have[3] = {false, false, false};
  for (size_t i = 0; i < ps.size() && i < 2; ++i) {
    const char* name = ps[i].first;
    if (!name) continue;
    for (int t = 0; t < 3; ++t)
      if (std::strstr(name, kTags[t])) have[t] = true;
  }
  std::string s = "  ps*";
  bool any = false;
  for (int t = 0; t < 3; ++t) {
    if (!have[t]) continue;
    s += ' ';
    s += kTags[t];
    any = true;
  }
  if (!any) s += " other";
  return s;
}

// Format 2 header suffix (after the old header text). chunk: kChunk in logcat, 0 in the file (one line a key).
inline std::string HeaderSuffix(uint64_t tab, int rows, size_t keys, const char* labels, bool merge,
                                uint64_t mixed = 0, size_t chunk = kChunk) {
  char text[160];
  std::snprintf(text, sizeof(text), " fmt=2 tab=%llu rows=%d keys=%zu labels=%s merge=%d mixed=%llu chunk=%zu",
                (unsigned long long)tab, rows, keys, labels, merge ? 1 : 0, (unsigned long long)mixed, chunk);
  return text;
}
// Format 2 end line (logcat and file): a table without it is incomplete (ring loss, a file pulled mid-write).
inline std::string EndLine(uint64_t tab) {
  char text[48];
  std::snprintf(text, sizeof(text), "gpu scopes end tab=%llu", (unsigned long long)tab);
  return text;
}
inline const char* LabelsMode(bool ordered, bool hostkey) {
  return !ordered ? "none" : hostkey ? "cur" : "next";
}

// One row as logcat lines: the old row text with the key's first kChunk bytes, then "gpu+ i/n <bytes>".
// parts = size / chunk + 1: a first line holding exactly `chunk` key bytes always has continuation lines (the
// last one may be empty), so a parser can tell a lost continuation from a key that ends there.
inline std::vector<std::string> RowLines(double ms, double x, double d, const std::string& key,
                                         size_t chunk = kChunk) {
  std::vector<std::string> out;
  if (chunk == 0) chunk = kChunk;
  const size_t parts = key.size() / chunk + 1;
  char head[64];
  std::snprintf(head, sizeof(head), "gpu %6.2f x%5.1f d%6.0f  ", ms, x, d);
  out.push_back(std::string(head) + key.substr(0, chunk));
  for (size_t i = 1; i < parts; ++i) {
    char tag[32];
    std::snprintf(tag, sizeof(tag), "gpu+ %zu/%zu ", i + 1, parts);
    out.push_back(std::string(tag) + (i * chunk < key.size() ? key.substr(i * chunk, chunk) : std::string()));
  }
  return out;
}

}  // namespace quest_gpuscopes
