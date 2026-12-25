#pragma once
// std-only pieces of the all-alias physical write watch (rex::runtime::g_physical_watch_all_aliases,
// src/system/xmemory.cpp): the exported counters and the page arithmetic / access rule PhysicalHeap uses.
// Host test: quest/cpu/tests/physical_watch_tests.cpp (bash quest/cpu/tests/run_physical_watch_tests.sh).
//
// Terms (one guest alias heap of physical memory, rex::memory::PhysicalHeap):
//   sps  host system page size (4 KiB on the Quest)
//   hao  the heap's host_address_offset (0 on the Quest; 0x1000 for 0xE0000000 on Windows / macOS)
//   pao  the physical address of the heap's first guest byte (0x1000 for 0xE0000000, else 0)
//   system page sp of the heap: host bytes [sp * sps, (sp + 1) * sps) of its view, physical
//   [sat_sub(sp * sps, hao) + pao, ...): the same formula PhysicalHeap::TriggerCallbacks uses.

#include <array>
#include <atomic>
#include <cstdint>

namespace rex::memory {

// Counters of the all-alias watch (cumulative since start, relaxed; any thread, incl. the fault handler). The
// GTA IV native renderer prints them per window in the "GTA4WATCH s4" line (sdk_*).
enum PhysicalWatchStat : uint32_t {
  kPwAliasArmPages,       // sdk_alias_arm: system pages protected in an alias whose own page table does not
                          //   have the page committed (the protections the old code skipped: hole 1b)
  kPwAliasFaults,         // sdk_xalias: write faults stamped on a watched page of such an alias (a write the old
                          //   code would have missed)
  kPwCommitOverWatched,   // sdk_commit: commits with write access over watched pages, stamped first (hole 1a)
  kPwStaleRecoveries,     // sdk_recov: stale-protection recoveries, stamped and unwatched in all aliases first
  kPwSiblingUnwatchPages, // sdk_sib_pages: system pages unwatched in another alias by one invalidation
  kPwProtectFailures,     // sdk_protfail: mprotect failures on arm / unwatch (must be 0: the VMA limit)
  kPwStatCount
};
extern std::array<std::atomic<uint64_t>, kPwStatCount> g_physical_watch_stats;

// True while the all-alias watch is in effect: rex::runtime::g_physical_watch_all_aliases is set (an atomic
// load only; src/system/xmemory.cpp). Fixed for the session once latched.
bool PhysicalWatchAllAliases();
// Sets rex::runtime::g_physical_watch_all_aliases when the protect_on_release cvar is off at this moment (that
// cvar leaves the views of released pages no-access, so "an alias without the page committed is still the
// read-write MapViews mapping" would not hold); the mode is then fixed for the session, whatever
// protect_on_release does later. Called once, before the first watch bit exists. Returns
// PhysicalWatchAllAliases().
bool LatchPhysicalWatchAllAliases();

namespace physical_watch {

// Physical address of the first byte of system page `sp` (sat_sub(sp * sps, hao) + pao).
constexpr uint32_t SystemPagePhysical(uint32_t sp, uint32_t sps, uint32_t hao, uint32_t pao) {
  const uint64_t host = uint64_t(sp) * sps;
  return uint32_t((host > hao ? host - hao : 0) + pao);
}

// The system pages of one heap (heap_size bytes from physical pao, sp_count system pages) for the physical
// range [lo, hi] (inclusive). inside == false: every page that overlaps the range (what a watch check must
// look at); inside == true: only pages whose bytes of the heap all lie in the range (what may be unwatched
// for a range the callbacks were invoked for: a partially covered page stays watched). False: none.
constexpr bool PhysicalToSystemPages(uint32_t lo, uint32_t hi, bool inside, uint32_t heap_size, uint32_t hao,
                                     uint32_t pao, uint32_t sps, uint32_t sp_count, uint32_t& first,
                                     uint32_t& last) {
  if (lo > hi || hi < pao || !heap_size || !sps || !sp_count) return false;
  const uint64_t heap_end = uint64_t(pao) + heap_size;  // exclusive
  if (lo >= heap_end) return false;
  // Heap-relative host offsets of the range clamped to the heap.
  const uint64_t r_lo = (lo > pao ? lo - pao : 0) + hao;
  const uint64_t r_hi = (uint64_t(hi) < heap_end ? uint64_t(hi) - pao : uint64_t(heap_size) - 1) + hao;
  uint64_t f, l;
  if (!inside) {
    f = r_lo / sps;
    l = r_hi / sps;
  } else {
    // A page's heap bytes: host [max(sp * sps, hao), min((sp + 1) * sps, heap_size + hao)).
    const uint64_t heap_host_end = uint64_t(heap_size) + hao;
    const bool lo_clamped = lo <= pao;  // the range starts at or before the heap: the first page's heap part
    const bool hi_clamped = uint64_t(hi) + 1 >= heap_end;
    f = lo_clamped ? uint64_t(hao) / sps : (r_lo + sps - 1) / sps;
    const uint64_t end = hi_clamped ? heap_host_end : r_hi + 1;  // exclusive
    const uint64_t last_full = hi_clamped ? (end + sps - 1) / sps : end / sps;
    if (last_full == 0) return false;
    l = last_full - 1;
  }
  if (l >= sp_count) l = sp_count - 1;
  if (f > l) return false;
  first = uint32_t(f);
  last = uint32_t(l);
  return true;
}

// The access the watch treats a system page of one alias as having. Arm (for_arm): the page is protected and
// gets its watch bit only when this is read-write. Unwatch: read-write is restored only when this is read-write.
// Off (all_aliases false), or the page committed in this alias, or read-write in this alias's table (e.g. a
// decommitted page, which keeps its protection): this alias's own access, as before. Otherwise the page is not
// committed in this alias, so its view is still the read-write mapping Memory::MapViews made (protect_on_release
// off): an arm protects it when the physical (parent) heap has it committed (some alias uses the page, so a write
// through this view must fault), an unwatch restores read-write (the state before the arm).
template <typename Access>
constexpr Access WatchAccess(bool all_aliases, bool own_committed, Access own, bool for_arm,
                             bool parent_committed, Access read_write, Access no_access) {
  if (!all_aliases || own_committed || own == read_write) return own;
  if (!for_arm) return read_write;
  return parent_committed ? read_write : no_access;
}

}  // namespace physical_watch
}  // namespace rex::memory
