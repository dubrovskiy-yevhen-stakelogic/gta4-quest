// PP-1: the pure logic of the pre-fence holder pass -- the switch bits, the slot tags, the read-only twin of
// NdpBuildCarrierHolders' chain, the "first appearance of a texture set" prediction and the window line "GTA4C pp".
// Std-only (host test quest/pp/tests/ pp_tests.cpp, run_pp_tests.sh with its mutants); the renderer glue is
// quest/pp/pp.inc (included at the end of quest/ndp/ndp_bind.inc), the hook point quest/xr/xr_m61.inc M61Fence(0) (the
// recorder's last call before its slot fence wait). Included at the end of quest/ndp/ndp_live.h (top level, before
// graphics_system.cpp's renderer namespace).
//
// Model. Before the fence of frame N the pass walks current_frame_ in order and, for every textured carrier, repeats
// NdpBuildCarrierHolders' source chain READ ONLY (SimCarrier: the BindKey dedupe from the opener, a stale record skipped,
// a failing declaration keep skipped, slots counted from 0 across every carrier) -- that numbers each new binding source
// with the slot k the walk will give it. A G carrier's new source on a P1 call is LAZY: its visit (NdpP1Visit) either
// aliases it to the P4a in-frame source or fills it. The pass predicts "filled" for the first appearance of a texture set
// in walk order (Seen: no in-frame source yet = SYNTH A3's `noframe`), builds the holder into pool slot k and TAGS the
// slot. The visit takes the holder only when the tag names the same native (di), the same lean record, the same
// shader-registry generation and the same frame (swap serial) of the current pass (epoch); otherwise -- and for every
// slot the pass did not prepare -- today's NdpFillHolder runs. A taken tag is cleared; a slot asked again (or a lower one)
// in the same pass is a second PFT call (the cached-backend replay): every tag dies (Tags::Take). A wrong prediction
// changes only cost: an extra holder is never read (waste), a missing one is built as today (miss).
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "../ndp/ndp_live.h"  // quest_ndp::BindKey / BindKeyOf / BindSourceStep / kSrc*

#ifndef PP_MUTANT
#define PP_MUTANT 0  // run_pp_tests.sh builds 1..kMutants: each must FAIL pp_tests
#endif

namespace quest_pp {

// ---- gta4_quest_pp bits (latched once per pass by the recorder; 0 = today's path) ------------------------------------
enum Bit : uint32_t {
  kPrefill = 1,   // the pass builds the predicted holders; the visit takes them by tag
  kWarm = 2,      // the pass only reads (touches / prefetches) what the walk touches first; no writes
  kIfWait = 4,    // skip the pass when the slot's submission already completed (no fence wait to hide it in)
  kTwin = 8,      // O1: every take is compared with today's NdpFillHolder into the same slot (twin / twin_bad)
  kTwinFix = 16,  // with kTwin: a differing take keeps today's holder (else the prepared one is used, as kPrefill)
  kPoison = 32,   // H7: every pool slot is poisoned at the pass; a slot used as a source without a build is a hit
  kNeg = 64,      // O1-neg: 1 of kNegEvery prepared holders gets one field corrupted; the twin must see it
  kKnown = 127,
};
inline constexpr uint32_t kNegEvery = 64;
inline constexpr uint64_t kPoisonMark = 0x50504F49534F4E21ull;  // "PPPOISON!" in quest_lean_record of a poisoned slot
inline constexpr uint64_t kNegFlip = 0x9E3779B97F4A7C15ull;     // xor into the corrupted holder's pipeline_memo_signature

// ---- the slot tags ---------------------------------------------------------------------------------------------------
// A prepared slot's identity: the native (g_ndp_frame_draws index), its lean record, the shader-registry generation the
// pass looked the material state object up with, the frame (g_ndp_swap_serial) and the pass (epoch; 0 = no tag). The
// material state object the copy came from (mat, its index in ndp_rec_mats_, and a weak reference: NdpRecMatOf clears
// the table at 512 entries, and a new object at the old address must not pass) is checked by the glue (kStaleMat).
struct Tag {
  uint32_t epoch = 0;
  uint32_t di = 0;
  const void* lean = nullptr;
  uint32_t registry = 0;
  uint64_t serial = 0;
  const void* mat = nullptr;
  uint32_t mat_idx = 0;
  std::weak_ptr<const void> mat_life;
  bool neg = false;  // kNeg corrupted this holder (the twin never lets it through, TWIN_FIX or not)
};
// The glue's material check (kStaleMat when false): the object the copy came from is alive and still at its index.
inline bool MatHolds(const Tag& t, const void* at_idx) {
  return !t.mat_life.expired() && (at_idx == t.mat || PP_MUTANT == 12);
}
// What the visit asks for (NdpP1Visit's reservation: di, record, registry; the frame's serial).
struct Want {
  uint32_t di = 0;
  const void* lean = nullptr;
  uint32_t registry = 0;
  uint64_t serial = 0;
  uint32_t pft = 1;  // g_pft_calls at the visit (the PFT call it belongs to)
};
// PrepareFrameTextures calls so far (NdpPftBegin counts every call, the cached-backend replay included; recorder thread,
// a plain store: no new branch in NdpPftBegin). Only the FIRST call after a pass may take its tags.
inline uint32_t g_pft_calls = 0;
enum Why : uint8_t { kOk, kNoTag, kStaleEpoch, kStaleSerial, kStaleTag, kStaleRegistry, kStaleMat, kWhyCount };
inline constexpr const char* kWhyNames[kWhyCount] = {"ok", "none", "epoch", "serial", "tag", "registry", "mat"};

// `pass_epoch`: the epoch the current pass started with. A tag of an older pass is no tag (that pass's frame is over);
// one of this pass killed by a second PFT call (epoch bumped since) is kStaleEpoch.
inline uint8_t TagWhy(const Tag& t, uint32_t epoch, uint32_t pass_epoch, const Want& w) {
  if (!t.epoch || t.epoch < pass_epoch) return kNoTag;
  if (t.epoch != epoch && PP_MUTANT != 1) return kStaleEpoch;
  if (t.serial != w.serial && PP_MUTANT != 2) return kStaleSerial;
  if (t.di != w.di && PP_MUTANT != 3) return kStaleTag;
  if (t.lean != w.lean && PP_MUTANT != 4) return kStaleTag;
  if (t.registry != w.registry && PP_MUTANT != 5) return kStaleRegistry;
  return kOk;
}

struct Tags {
  std::vector<Tag> v;
  uint32_t epoch = 0;       // the current one (bumped by NewPass and by a second PFT call: every older tag is stale)
  uint32_t pass_epoch = 0;  // the epoch NewPass set (tags below it belong to an earlier pass: no tag)
  int64_t last_k = -1;      // the last slot asked since the pass (the walk asks lazy slots in increasing order)
  uint32_t pft_first = 1;   // the PFT call the pass's tags are for: g_pft_calls at the pass + 1
  void Bump() { ++epoch; }  // (32 bits: ~4 years of frames at 36 fps before a wrap)
  void NewPass(uint32_t pft_now = 0) {
    Bump();
    pass_epoch = epoch;
    last_k = -1;
    pft_first = pft_now + 1;
  }
  void Set(uint32_t k, const Tag& t) {
    if (v.size() <= k) v.resize(size_t(k) + 1);
    v[k] = t;
    v[k].epoch = epoch;
  }
  // The visit of lazy slot k: kOk takes (and clears) the tag. A slot at or below the last one asked since the pass is a
  // second PFT call over the same frame (it numbers its slots from 0 again): every tag dies first.
  uint8_t Take(uint32_t k, const Want& w) {
    // a later PFT call than the pass's first one (not only a slot at or below the last)
    if (w.pft != pft_first && epoch == pass_epoch && PP_MUTANT != 13) Bump();
    if (int64_t(k) <= last_k && PP_MUTANT != 6) Bump();
    last_k = int64_t(k);
    if (k >= v.size()) return kNoTag;
    Tag& t = v[k];
    const uint8_t why = TagWhy(t, epoch, pass_epoch, w);
    if (why == kOk && PP_MUTANT != 7) t.epoch = 0;
    return why;
  }
  const Tag* At(uint32_t k) const { return k < v.size() ? &v[k] : nullptr; }
};

// ---- the chain, read only (NdpBuildCarrierHolders) -------------------------------------------------------------------
// The opener: a G carrier right behind a G carrier (split: every native starts from a holder), else the walk's command
// right before the carrier must be a DrawIndexedPrimitive with a pipeline state (ok) -- else the carrier builds nothing.
struct Opener {
  bool split = false;
  bool ok = false;
  quest_ndp::BindKey key{};
};
// One native draw of the carrier: its record is current (NdpRecordOf), its declaration object exists (NdpDeclKeep), its
// BindKey (used | VsTex, the texset id, used, tex_sig) and the texset id the P4a table is keyed with.
struct Native {
  bool record = false;
  bool keep = false;
  quest_ndp::BindKey key{};
  uint64_t texset = 0;
};
struct NewSrc {
  uint32_t k = 0;  // the slot the walk gives it
  uint32_t j = 0;  // the native's index in the carrier
};
// The carrier's new sources from slot `used` (advanced); `src` (count entries, optional) gets every native's source as
// ndp_bind_src_ would hold it (kSrcNone where the walk leaves none). Returns the slots taken (= NdpBuildCarrierHolders'
// return). `facts(j)` -> Native.
template <class Facts>
uint32_t SimCarrier(const Opener& o, uint32_t count, const Facts& facts, uint32_t& used, std::vector<NewSrc>& out,
                    int32_t* src = nullptr) {
  using quest_ndp::BindKey;
  if (!o.split && !o.ok) return 0;
  BindKey prev = o.split ? BindKey{false, ~uint64_t{0}, ~0u, ~uint64_t{0}} : o.key;
  int32_t prev_src = o.split ? quest_ndp::kSrcNone : quest_ndp::kSrcOpener;
  uint32_t built = 0;
  for (uint32_t j = 0; j < count; ++j) {
    const Native n = facts(j);
    if (!n.record && PP_MUTANT != 8) continue;
    if (quest_ndp::BindSourceStep(prev, n.key) == quest_ndp::kBindReusePrev) {
      if (src) src[j] = prev_src;
      continue;
    }
    if (!n.keep && PP_MUTANT != 9) continue;
    const uint32_t k = used++;
    out.push_back({k, j});
    if (src) src[j] = int32_t(k);
    prev_src = int32_t(k);
    if (PP_MUTANT != 10) prev = n.key;
    ++built;
  }
  return built;
}
// A G carrier's new sources are lazy on a P1 call unless it is an odd O-CL sample (Mirror | Odd: the full path).
constexpr bool LazyCarrier(bool p1, bool g, bool mirror, bool odd) { return p1 && g && !(mirror && odd); }

// ---- the prediction: the first appearance of a texture set in walk order --------------------------------------------
// A small open-addressing set of texset ids with a generation per slot (Reset is O(1)). Full (3/4): every further id
// counts as seen -- no prediction, never a wrong holder (a miss).
struct Seen {
  static constexpr uint32_t kCap = 8192;
  std::vector<uint64_t> key;
  std::vector<uint32_t> gen;
  uint32_t g = 1, n = 0;
  uint32_t full = 0;  // ids refused because the set was full (this pass)
  void Reset() {
    if (key.empty()) {
      key.assign(kCap, 0);
      gen.assign(kCap, 0);
    }
    if (++g == 0) {
      std::fill(gen.begin(), gen.end(), 0u);
      g = 1;
    }
    n = 0;
    full = 0;
  }
  // true: `id` was not in the set (inserted now). id 0 (no texset): never new.
  bool Insert(uint64_t id) {
    if (!id || key.empty()) return false;
    uint64_t h = id * 0x9E3779B97F4A7C15ull;
    for (uint32_t i = 0; i < kCap; ++i) {
      const uint32_t s = uint32_t((h >> 40) + i) & (kCap - 1);
      if (gen[s] != g) {
        if (n >= kCap / 4 * 3) {
          ++full;
          return false;
        }
        gen[s] = g;
        key[s] = id;
        ++n;
        return true;
      }
      if (key[s] == id) return PP_MUTANT == 11;
    }
    return false;
  }
};

// take / miss / waste of one frame: predicted (prepared) slots vs the slots the walk filled lazily.
struct Outcome {
  uint32_t take = 0, miss = 0, waste = 0;
};
inline Outcome Score(const std::vector<uint32_t>& prepared, const std::vector<uint32_t>& filled) {
  Outcome o;
  std::vector<uint32_t> p = prepared, f = filled;
  std::sort(p.begin(), p.end());
  std::sort(f.begin(), f.end());
  size_t i = 0, j = 0;
  while (i < p.size() || j < f.size()) {
    if (j == f.size() || (i < p.size() && p[i] < f[j])) {
      ++o.waste;
      ++i;
    } else if (i == p.size() || f[j] < p[i]) {
      ++o.miss;
      ++j;
    } else {
      ++o.take;
      ++i;
      ++j;
    }
  }
  return o;
}

// ---- the window (every 300 recorder passes; also cut at a bits switch) ----------------------------------------------
inline constexpr uint32_t kWindow = 300;
enum Skip : uint8_t { kSkOff, kSkNoTex, kSkNoP1, kSkNoWait, kSkDup, kSkDone, kSkips };
inline constexpr const char* kSkipNames[kSkips] = {"off", "notex", "nop1", "nowait", "dup", "done"};
// The quarter of the pass's predicted slots `n` that slot k falls in (0..3; past the prediction = 3).
inline uint32_t PosBin(uint32_t k, uint32_t n) {
  if (PP_MUTANT == 14) return 0;
  return n ? uint32_t(std::min<uint64_t>(3, uint64_t(k) * 4 / n)) : 3u;
}
struct Window {
  uint32_t bits = 0;
  bool open = false;
  uint32_t frames = 0, ran = 0;
  uint32_t skip[kSkips] = {};
  // the pass (per ran frame in the line)
  uint64_t carriers = 0, gcarriers = 0, natives = 0, reserve = 0, lazy = 0, pred = 0, prefill = 0, nomat = 0,
           warm = 0, seen_full = 0;
  uint64_t pass_ns = 0, pass_cpu_ns = 0, fill_pass_ns = 0, fill_pass_n = 0;
  // the walk (per frame in the line)
  uint64_t take = 0, miss = 0, waste = 0;
  uint64_t stale[kWhyCount] = {};
  uint64_t tag_pos[4] = {};  // stale[tag] by the slot's quarter of the pass's predicted slots (PosBin)
  uint32_t tag_frames = 0;   // frames with a stale[tag] (one shift of the chain kills every later take of its frame)
  uint64_t fill_walk_ns = 0, fill_walk_n = 0;
  // the fence after the pass (ran frames whose fence wait was seen)
  std::vector<uint32_t> fence_left;  // 0.01 ms units
  uint32_t fence_n = 0, absorbed = 0;
  // the oracle
  uint64_t twin = 0, twin_bad = 0, neg = 0, poison = 0, poison_hits = 0, stale_owning = 0;
  void Clear() { *this = Window{}; }
  void Fence(int64_t left_ns) {
    ++fence_n;
    if (left_ns >= 50000) ++absorbed;  // (>= 0.05 ms still waited after the pass: the pass was hidden in the wait)
    if (fence_left.size() < 1024) fence_left.push_back(uint32_t(std::min<int64_t>(left_ns / 10000, 0xFFFFFFF)));
  }
  static double Pct(std::vector<uint32_t> v, double q) {
    if (v.empty()) return -1.0;
    size_t rank = size_t((double(v.size()) * q + 99.999999) / 100.0);
    rank = std::clamp<size_t>(rank, 1, v.size());
    std::nth_element(v.begin(), v.begin() + std::ptrdiff_t(rank - 1), v.end());
    return v[rank - 1] / 100.0;
  }
  // GTA4C pp b=<bits> w=<n> frames= ran= cut=<0|1> skip[..]= | pass carriers= ... | walk take= ... | fence ... | oracle
  std::string Line(uint32_t w, bool cut) const {
    const double r = ran ? double(ran) : 1.0, f = frames ? double(frames) : 1.0;
    char buf[1400];
    const double p50 = Pct(fence_left, 50.0), p90 = Pct(fence_left, 90.0);
    char left[48];
    if (p50 < 0) std::snprintf(left, sizeof(left), "na");
    else std::snprintf(left, sizeof(left), "%.2f/%.2f", p50, p90);
    std::snprintf(
        buf, sizeof(buf),
        "GTA4C pp b=%u w=%u frames=%u ran=%u cut=%d skip[off,notex,nop1,nowait,dup,done]=%u,%u,%u,%u,%u,%u"
        " | pass carriers=%.1f gcarriers=%.1f natives=%.1f reserve=%.1f lazy=%.1f pred_fill=%.1f prefill=%.1f"
        " nomat=%.2f warm=%.1f seen_full=%llu pass_ns=%.0f pass_cpu_ns=%.0f fill_ns[pass]=%.0f"
        " | walk take=%.1f miss=%.1f waste=%.1f stale[tag,registry,serial,mat,epoch]=%llu,%llu,%llu,%llu,%llu"
        " tag_pos[q1,q2,q3,q4]=%llu,%llu,%llu,%llu tag_frames=%u"
        " fill_ns[walk]=%.0f fill_n[walk]=%.1f"
        " | fence n=%u left=%s absorbed=%.1f"
        " | oracle twin=%llu twin_bad=%llu neg=%llu poison=%llu poison_hits=%llu stale_owning=%llu",
        bits, w, frames, ran, cut ? 1 : 0, skip[kSkOff], skip[kSkNoTex], skip[kSkNoP1], skip[kSkNoWait], skip[kSkDup],
        skip[kSkDone], carriers / r, gcarriers / r, natives / r, reserve / r, lazy / r, pred / r, prefill / r, nomat / r,
        warm / r, (unsigned long long)seen_full, pass_ns / r, pass_cpu_ns / r,
        fill_pass_n ? double(fill_pass_ns) / double(fill_pass_n) : 0.0, take / f, miss / f, waste / f,
        (unsigned long long)stale[kStaleTag], (unsigned long long)stale[kStaleRegistry],
        (unsigned long long)stale[kStaleSerial], (unsigned long long)stale[kStaleMat],
        (unsigned long long)stale[kStaleEpoch], (unsigned long long)tag_pos[0], (unsigned long long)tag_pos[1],
        (unsigned long long)tag_pos[2], (unsigned long long)tag_pos[3], tag_frames, fill_walk_n ? double(fill_walk_ns) / double(fill_walk_n) : 0.0,
        fill_walk_n / f, fence_n, left, fence_n ? 100.0 * absorbed / fence_n : 0.0, (unsigned long long)twin, (unsigned long long)twin_bad,
        (unsigned long long)neg, (unsigned long long)poison, (unsigned long long)poison_hits,
        (unsigned long long)stale_owning);
    return buf;
  }
};

// The recorder's PP state (NdpP1::pp in quest/ndp/ndp_bind.inc): the tags, the pass's scratch, the window.
struct State {
  Tags tags;
  Seen seen;
  Window win;
  std::vector<NewSrc> scratch;
  uint32_t bits = 0;          // the latch of the last pass (the takes of its frame use it)
  uint32_t w = 0;             // windows logged
  bool hooked = false;        // the M61Fence hook is registered (quest_xr::M61SetPrePass)
  uint64_t pass_serial = 0;   // g_ndp_swap_serial of the last pass that ran (0: none)
  bool pass_ran = false;      // the last pass built / warmed (its frame's PFT takes)
  uint32_t prepared = 0;      // holders the last pass prepared (waste = prepared - taken, settled at the next pass)
  uint32_t taken = 0;         // ... taken since
  uint32_t neg_tick = 0;      // kNeg's counter
  int64_t pass_end_ns = 0;    // the pass's end (fence_left = the wait after it); 0: no pass before this wait
  bool poisoned = false;      // the last pass poisoned the pool (the next pass counts the hits)
  uint64_t call_serial = 0;   // g_ndp_swap_serial of the last pass call (a second slot wait of a frame: dup)
  uint32_t mat_mru = 0;       // the pass's own MRU index into ndp_rec_mats_ (find only: the renderer's MRU untouched)
  uint32_t twin_logs = 0;     // pp-twin detail lines logged (16 per process)
  uint32_t used_pred = 0;     // the last pass's slot count (SimCarrier's `used` after the walk: PosBin's denominator)
  uint64_t tag_serial = 0;    // the frame whose first stale[tag] was counted (tag_frames)
};

}  // namespace quest_pp
