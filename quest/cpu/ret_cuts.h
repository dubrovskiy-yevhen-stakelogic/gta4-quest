// The std-only part of the command retirer cuts (gta4_quest_ret / gta4_quest_ret_check / gta4_quest_ret_nc /
// gta4_quest_ret_pf). Renderer glue: quest/cpu/ret_cuts.inc (cvars, the latch in ClearNativeFrameCommands, the GTA4CPU
// ret line). Hooks: native_owned_commands.h (NativeCommandPool::RetireBatchQuest, NativeCommandRetirer::RunQuest) and
// graphics_system.h (~CapturePinFrame). Host test: quest/cpu/tests/ret_cuts_tests.cpp (bash
// quest/cpu/tests/run_ret_cuts_tests.sh).
//
// Every cut changes only how the retirer does its work (prefetch, the shape of the free-slot hand-back, prefetch while
// releasing a pin frame), never what it does: the same objects are recycled / released in the same order and the
// pools' free arrays receive the same slots in the same order. With gta4_quest_ret 0 the retirer runs today's code
// (one predictable branch per retired entry; one thread_local null test per ~CapturePinFrame).
#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>
#if !defined(__GNUC__) && !defined(__clang__) && (defined(_M_X64) || defined(_M_IX86))
#include <xmmintrin.h>
#endif

namespace quest_ret {

// gta4_quest_ret bits (implemented ones marked *).
inline constexpr uint32_t kPrefetch = 1u;       // * P1 prefetch-for-write of the slot `distance` commands ahead
inline constexpr uint32_t kMaskedRestore = 2u;  //   P2 (not implemented: only after P1 is measured)
inline constexpr uint32_t kFreeArray = 4u;      // * P3 free slots handed back as one array per pool per batch
inline constexpr uint32_t kPinRelease = 8u;     // * P4 pin-frame release in ~vector order with lookahead prefetch
inline constexpr uint32_t kSnapSink = 16u;      //   P5 (not implemented: expected < 0.5 ms)
inline constexpr uint32_t kImplemented = kPrefetch | kFreeArray | kPinRelease;

// gta4_quest_ret_nc bits (negative controls, never in fps runs; each forces a check of its injection):
inline constexpr uint32_t kNcFreeOrder = 1u;  // P3: once per window one batch's own array is not reversed -> caught
inline constexpr uint32_t kNcPinOrder = 2u;   // P4: once per window one pin frame is released in the other order
inline constexpr uint32_t kNcAll = kNcFreeOrder | kNcPinOrder;

inline constexpr uint32_t kDefaultDistance = 2;  // gta4_quest_ret_pf 0
inline constexpr uint32_t kMaxDistance = 8;
inline constexpr size_t kPinDistance = 8;  // P4 lookahead (entries)

// What ClearNativeFrameCommands latched for one retired entry (stored in the retirer's Entry, so a live cvar change
// never splits a batch).
struct Latch {
  uint8_t bits = 0;
  uint8_t distance = 0;
  uint8_t nc = 0;
  uint8_t pad = 0;
  uint32_t check = 0;   // every N-th batch / pin frame also checked (0: off)
  uint32_t window = 0;  // the recorder's window serial: a new one re-arms the negative controls
};
inline Latch MakeLatch(uint32_t cvar_bits, uint32_t cvar_distance, uint32_t check, uint32_t nc, uint32_t window) {
  Latch latch;
  latch.bits = uint8_t(cvar_bits & kImplemented);
  if (!latch.bits) return latch;
  uint32_t distance = cvar_distance ? cvar_distance : kDefaultDistance;
  if (distance > kMaxDistance) distance = kMaxDistance;
  latch.distance = uint8_t(distance);
  latch.nc = uint8_t(nc & kNcAll);
  latch.check = check;
  latch.window = window;
  return latch;
}

// Prefetch for write (PRFM PSTL1KEEP on arm64). Never faults, changes no state.
inline void PrefetchW(const void* p) {
#if defined(__GNUC__) || defined(__clang__)
  __builtin_prefetch(p, 1, 3);
#elif defined(_M_X64) || defined(_M_IX86)
  _mm_prefetch(static_cast<const char*>(p), _MM_HINT_T0);
#else
  (void)p;
#endif
}
// Prefetch for read (PRFM PLDL1KEEP on arm64): the line comes in shared, no other core's copy is invalidated.
inline void PrefetchR(const void* p) {
#if defined(__GNUC__) || defined(__clang__)
  __builtin_prefetch(p, 0, 3);
#elif defined(_M_X64) || defined(_M_IX86)
  _mm_prefetch(static_cast<const char*>(p), _MM_HINT_T0);
#else
  (void)p;
#endif
}
// Every cache line of [p, p + bytes) (the first line aligned down). Returns the lines issued.
inline uint32_t PrefetchLinesW(const void* p, size_t bytes) {
  if (!p || !bytes) return 0;
  const uintptr_t begin = reinterpret_cast<uintptr_t>(p) & ~uintptr_t(63);
  const uintptr_t end = reinterpret_cast<uintptr_t>(p) + bytes;
  uint32_t lines = 0;
  for (uintptr_t line = begin; line < end; line += 64, ++lines) PrefetchW(reinterpret_cast<const void*>(line));
  return lines;
}

// Counters (the retirer thread accumulates per entry, then publishes into Shared).
enum Counter : uint32_t {
  kEntries,     // entries retired with bits != 0
  kCmds,        // commands in them
  kForeign,     // of them recycled into another pool (lean expansions)
  kPfCmds,      // P1: commands prefetched
  kPfLines,     // P1: lines issued
  kRuns,        // what today's path would call ReturnList (own non-empty + foreign runs)
  kRlCalls,     // free-list hand-backs taken (P3: one per pool per batch)
  kRlSlots,     // slots handed back
  kPinFrames,   // P4: pin frames released by the helper (bundles + nested)
  kPins,        // P4: entries released
  kPinPf,       // P4: prefetches issued
  kR3Checks,    // P3 batches checked against today's intrusive list
  kR3Bad,       // must be 0
  kR4Checks,    // P4 pin frames checked
  kR4Bad,       // must be 0
  kNcR3Inj,
  kNcR3Caught,
  kNcR4Inj,
  kNcR4Caught,
  kNcR3Armed,   // windows that requested the P3 control (armed at the window's first entry, also without bit 4)
  kNcR4Armed,   // windows that requested the P4 control (also without bit 8)
  kCount
};
inline constexpr const char* kCounterNames[kCount] = {
    "ent",    "cmds",  "exp",    "pf",        "pf_lines", "runs",      "rl_calls", "rl_slots", "pin_frames", "pins",
    "pin_pf", "r3",    "r3_bad", "r4",        "r4_bad",   "r3_inj",    "r3_caught", "r4_inj",  "r4_caught",
    "r3_arm", "r4_arm"};
using Counts = std::array<uint64_t, kCount>;
struct Shared {
  std::array<std::atomic<uint64_t>, kCount> c{};
  Counts Snapshot() const {
    Counts out{};
    for (uint32_t i = 0; i < kCount; ++i) out[i] = c[i].load(std::memory_order_relaxed);
    return out;
  }
};

// The retirer thread's state (one per NativeCommandRetirer; only that thread touches it).
struct State {
  Counts local{};
  uint32_t window = 0;
  bool window_seen = false;
  bool nc_free_left = false;  // P3 injection still to do in this window
  bool nc_pin_left = false;   // P4 injection still to do in this window
  uint32_t check = 0;
  uint64_t batch_phase = 0, pin_phase = 0;
  void BeginEntry(const Latch& latch) {
    check = latch.check;
    if (!window_seen || latch.window != window) {
      window_seen = true;
      window = latch.window;
      // A requested control is counted as armed even when its cut is not latched (it can then never be injected,
      // and NcMisses reports it): a nc window that tested nothing is a miss, never a silent 0.
      if (latch.nc & kNcFreeOrder) ++local[kNcR3Armed];
      if (latch.nc & kNcPinOrder) ++local[kNcR4Armed];
      nc_free_left = (latch.nc & kNcFreeOrder) && (latch.bits & kFreeArray);
      nc_pin_left = (latch.nc & kNcPinOrder) && (latch.bits & kPinRelease);
    }
    ++local[kEntries];
  }
  bool BatchCheckDue() { return check && ++batch_phase % check == 0; }
  bool PinCheckDue() { return check && ++pin_phase % check == 0; }
  void EndEntry(Shared& shared) {
    for (uint32_t i = 0; i < kCount; ++i)
      if (local[i]) shared.c[i].fetch_add(local[i], std::memory_order_relaxed);
    local = {};
  }
};

// P4: the release order of std::vector's destructor on this standard library, probed once (libc++: back to front,
// __base_destruct_at_end; MSVC: front to back). The helper releases in exactly that order.
inline bool VectorDestroysBackward() {
  static const bool backward = [] {
    struct Probe {
      int id;
      int* log;
      size_t* n;
      Probe(int i, int* l, size_t* k) : id(i), log(l), n(k) {}
      Probe(Probe&& o) noexcept : id(o.id), log(o.log), n(o.n) { o.log = nullptr; }
      Probe(const Probe&) = delete;
      ~Probe() {
        if (log && *n < 3) log[(*n)++] = id;
      }
    };
    int log[3] = {-1, -1, -1};
    size_t n = 0;
    {
      std::vector<Probe> v;
      v.reserve(3);
      for (int i = 0; i < 3; ++i) v.emplace_back(i, log, &n);
    }
    return n == 3 && log[0] == 2 && log[1] == 1 && log[2] == 0;
  }();
  return backward;
}

// P4: the control block of a shared_ptr prefetched for write (the release's atomic decrement takes that line
// exclusive anyway) and the object for read only: most pinned objects (textures, buffers, shader states) survive the
// release and are read by the render worker / recorder / vkplay, so a write prefetch would steal their lines; the last
// release's destructor still finds the object's line nearby. The control block is the word of the shared_ptr that is
// not get() (libc++ and MSVC: {pointer, control block}); a wrong guess only prefetches a harmless line.
template <typename P>
inline uint32_t PrefetchPin(const P& pin) {
  const void* object = pin.get();
  if (!object) return 0;
  static_assert(sizeof(P) == 2 * sizeof(void*), "shared_ptr is two words");
  const void* words[2];
  std::memcpy(words, static_cast<const void*>(&pin), sizeof(words));
  const void* control = words[0] == object ? words[1] : (words[1] == object ? words[0] : nullptr);
  uint32_t issued = 0;
  if (control) {
    PrefetchW(control);
    ++issued;
  }
  PrefetchR(object);
  return issued + 1;
}

// The retirer thread's P4 context while it processes an entry with kPinRelease (RunQuest); null everywhere else, so
// every other thread's ~CapturePinFrame (and the retirer's with the bit off) runs today's ~vector.
inline thread_local State* t_pins = nullptr;

// P4 check reference: the order in which a real std::vector of `n` elements of this library destroys them (indices),
// taken by destroying a vector of n logging probes -- independent of VectorDestroysBackward(), of the helper's
// `backward` flag and of the element count the probe used (check only: allocates).
inline void RealVectorOrder(size_t n, std::vector<size_t>& order) {
  struct Probe {
    size_t id;
    std::vector<size_t>* log;
    Probe(size_t i, std::vector<size_t>* l) : id(i), log(l) {}
    Probe(Probe&& o) noexcept : id(o.id), log(o.log) { o.log = nullptr; }
    Probe(const Probe&) = delete;
    ~Probe() {
      if (log) log->push_back(id);
    }
  };
  order.clear();
  order.reserve(n);
  std::vector<Probe> v;
  v.reserve(n);
  for (size_t i = 0; i < n; ++i) v.emplace_back(i, &order);
}  // v destroyed here: `order` receives its real destruction order

// P4: releases `pins` (a std::vector of shared_ptr) in ~vector's order, prefetching the entry kPinDistance releases
// ahead. The vector keeps its size (its destructor then destroys empty shared_ptrs). Nested pin frames released here
// recurse through their own ~CapturePinFrame (same context). Check (every N-th frame, or the injected one): the
// release sequence equals the destruction order of a real std::vector of the same size (RealVectorOrder) over a
// snapshot taken before, and every entry is empty afterwards -- so a wrong probe (VectorDestroysBackward) is caught.
// `backward`: the order to reproduce (ReleasePins passes the probe's; the host test drives both branches).
template <typename Vec>
void ReleasePinsInOrder(State& s, Vec& pins, bool backward) {
  const size_t n = pins.size();
  ++s.local[kPinFrames];
  s.local[kPins] += n;
  if (!n) return;
  bool inject = false;
  if (s.nc_pin_left && n >= 2 && pins.front().get() != pins.back().get()) {
    inject = true;
    s.nc_pin_left = false;
    ++s.local[kNcR4Inj];
  }
  const bool check = inject || s.PinCheckDue();
  std::vector<const void*> expected, seen;
  if (check) [[unlikely]] {
    std::vector<size_t> order;
    RealVectorOrder(n, order);
    expected.reserve(n);
    seen.reserve(n);
    for (const size_t i : order) expected.push_back(i < n ? pins[i].get() : nullptr);
  }
  uint64_t prefetched = 0;
  if (backward != inject) {
    for (size_t i = 0; i < kPinDistance && i < n; ++i) prefetched += PrefetchPin(pins[n - 1 - i]);
    for (size_t i = n; i-- > 0;) {
      if (i >= kPinDistance) prefetched += PrefetchPin(pins[i - kPinDistance]);
      if (check) [[unlikely]] seen.push_back(pins[i].get());
      pins[i].reset();
    }
  } else {
    for (size_t i = 0; i < kPinDistance && i < n; ++i) prefetched += PrefetchPin(pins[i]);
    for (size_t i = 0; i < n; ++i) {
      if (i + kPinDistance < n) prefetched += PrefetchPin(pins[i + kPinDistance]);
      if (check) [[unlikely]] seen.push_back(pins[i].get());
      pins[i].reset();
    }
  }
  s.local[kPinPf] += prefetched;
  if (check) [[unlikely]] {
    ++s.local[kR4Checks];
    // The order is what the negative control breaks; a non-empty entry or a changed size is a real defect even in
    // the injected frame (never hidden behind the control).
    bool released = pins.size() == n;
    for (const auto& pin : pins) released &= !pin;
    if (!released) ++s.local[kR4Bad];
    if (seen != expected) ++s.local[inject ? kNcR4Caught : kR4Bad];
  }
}
template <typename Vec>
void ReleasePins(State& s, Vec& pins) {
  ReleasePinsInOrder(s, pins, VectorDestroysBackward());
}

// Negative controls armed but never injected (no opportunity in the window, or the cut's bit not latched) plus
// injected but not caught. Must be 0 in every nc window. (A control injected in the last entries of a window can be
// published after the recorder's snapshot and counted in the next window: a spurious arm/inj split is possible only
// when the window had no opportunity before its very end.)
inline uint64_t NcMisses(const Counts& c) {
  const auto missing = [](uint64_t want, uint64_t got) { return want - (got < want ? got : want); };
  return missing(c[kNcR3Armed], c[kNcR3Inj]) + missing(c[kNcR3Inj], c[kNcR3Caught]) +
         missing(c[kNcR4Armed], c[kNcR4Inj]) + missing(c[kNcR4Inj], c[kNcR4Caught]);
}

// The GTA4CPU ret line. `c`: counter deltas of the window; `ret_cpu_ms`: the retirer thread's CPU over the window
// (-1 unknown); frames: recorded frames (ClearNativeFrameCommands calls) of the window.
struct LineInputs {
  uint64_t serial = 0;
  Latch latch;
  bool async = true;
  double seconds = 0;
  uint64_t frames = 0;
  double ret_cpu_ms = -1;
  uint64_t slabs_title = 0, slabs_exp = 0;
};
inline std::string FormatLine(const LineInputs& in, const Counts& c) {
  using u = unsigned long long;
  char b[320];
  std::string s;
  const double f = in.frames ? double(in.frames) : 1.0;
  const double e = c[kEntries] ? double(c[kEntries]) : 1.0;
  const bool bad = c[kR3Bad] || c[kR4Bad];
  std::snprintf(b, sizeof(b),
                "GTA4CPU ret w=%llu bits=%u pf=%u chk=%u nc=%u async=%d s=%.1f frames=%llu bad=%d ret_ms/f=%.3f "
                "ret_ms/ent=%.3f",
                u(in.serial), unsigned(in.latch.bits), unsigned(in.latch.distance), in.latch.check,
                unsigned(in.latch.nc), in.async ? 1 : 0, in.seconds, u(in.frames), bad ? 1 : 0,
                in.ret_cpu_ms >= 0 ? in.ret_cpu_ms / f : -1.0, in.ret_cpu_ms >= 0 ? in.ret_cpu_ms / e : -1.0);
  s += b;
  const auto section = [&](const char* name, uint32_t first, uint32_t last) {
    s += " | ";
    s += name;
    for (uint32_t i = first; i <= last; ++i) {
      std::snprintf(b, sizeof(b), " %s=%llu", kCounterNames[i], u(c[i]));
      s += b;
    }
  };
  section("cnt", kEntries, kPinPf);
  std::snprintf(b, sizeof(b), " slabs=%llu/%llu", u(in.slabs_title), u(in.slabs_exp));
  s += b;
  std::snprintf(b, sizeof(b), " | must r3_bad=%llu r4_bad=%llu nc_miss=%llu", u(c[kR3Bad]), u(c[kR4Bad]),
                u(in.latch.nc ? NcMisses(c) : 0));
  s += b;
  std::snprintf(b, sizeof(b), " | chk r3=%llu r4=%llu", u(c[kR3Checks]), u(c[kR4Checks]));
  s += b;
  section("nc", kNcR3Inj, kNcR4Armed);
  return s;
}

}  // namespace quest_ret
