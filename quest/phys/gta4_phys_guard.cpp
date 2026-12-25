// Physics contact-manifold guard.
//
// A rare SIGSEGV in guest physics code is read as the late symptom of a corruption (one common cause
// is likely, not proven): garbage values circulating as contact manifolds of the pool at world+12
// (small integers in a composite root's child table, an odd manifold pointer, a contact count of
// 0xF28028, a free-stack entry of 0x86). The predicates in phys_manifold_guard.h check every value
// against the pool layout itself (entry boundary, contact count 0..6, child count 0..130, stack room).
// This file wires them to:
//   - sub_8297CE78's two child walks (GTA4_PhysChildCheck, called by the stale guards of
//     glue/.../src/android/android_stale_object_guard.cpp, which the generated code calls; at slot 0
//     also for a null / stale child, so the root's +124 is checked before any early return) and their
//     next-slot test (GTA4_PhysWalkBound, a generated-code patch: under contain no slot at or past the
//     130-slot table is loaded),
//   - sub_8296E638 (refresh contact points), sub_82952FD8 (pool allocate: the tracker only),
//     sub_8296E288 (add a contact, diagnostic only): strong sub_X overrides of the generated weak
//     symbols,
//   - the checks of sub_82952FD8 (GTA4_PhysAllocLocked), sub_8296DA90 (GTA4_PhysReleaseLocked) and
//     sub_8293FC88 (GTA4_PhysInlinePush, site kSitePushOne): generated-code patches right after the
//     title took its pool lock, so the value checked is the value the title pops / pushes (until then
//     function hooks checked before the title's lock),
//   - the two inlined free-stack pushes in sub_82998860 (0x829990B4) and sub_82946028 (0x82946248)
//     (GTA4_PhysInlinePush, called by a generated-code patch under the title's own pool lock),
//   - the self-collision child-table bound of sub_82998860 (GTA4_PhysSelfColFull at the pair-loop
//     top, GTA4_PhysSelfColDone before the final copies) and the null allocate of sub_829A34A8
//     (GTA4_PhysAllocNull), generated-code patches as well.
// The decisions live in phys_guard_hooks.h (host-tested); this file is the guest environment.
// Healthy state: guest loads only (plus host-side tracker bits), then the original runs unchanged.
// Diagnostics are always on (first 16 events per kind, then counters on "phys-guard:" lines);
// containment (skip / do not push / discard / reset the memory-unsafe value) runs when
// gta4_quest_phys_guard = 1 (default) unless the polled prop debug.gta4.phys_guard says 0.
#include <android/log.h>
#include <sys/prctl.h>
#include <sys/system_properties.h>
#include <time.h>
#include <unistd.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

#include <rex/cvar.h>
#include <rex/runtime.h>

#include "gta4_init.h"
#include "phys/phys_guard_hooks.h"
#include "phys/phys_manifold_guard.h"

REXCVAR_DEFINE_INT32(gta4_quest_phys_guard, 1, "GTA IV/Stability",
                     "Physics manifold guard: 0 = diagnostics only, "
                     "1 = also contain values that are memory-unsafe by the pool layout (skip a bad child, "
                     "do not push it to the free stack, discard a bad free-stack top, reset a bad count). "
                     "Prop debug.gta4.phys_guard (0 / 1) overrides it, polled every 2 s");

namespace {

using quest_phys::Check;
using quest_phys::Counter;
using quest_phys::Kind;
using quest_phys::PoolView;

constexpr const char* kTag = "gta4-quest";

// ---- guest memory -------------------------------------------------------------------------------
// Recently confirmed readable 4 KB pages, valid while their heap's access epoch is unchanged (the
// same cache as android_stale_object_guard.cpp; only the fallback / event paths use it).
struct ReadablePage {
  const void* heap = nullptr;
  uint64_t epoch = 0;
  uint32_t page = UINT32_MAX;
};
thread_local ReadablePage t_pages[16];
thread_local uint32_t t_page_cursor = 0;

bool PageReadable(rex::memory::Memory* memory, uint32_t address) {
  auto* heap = memory->LookupHeap(address);
  if (!heap) return false;
  const uint64_t epoch = heap->access_epoch();
  const uint32_t page = address >> 12;
  for (const ReadablePage& cached : t_pages) {
    if (cached.page == page && cached.heap == heap && cached.epoch == epoch && epoch) return true;
  }
  const uint32_t first = page << 12;
  using rex::memory::PageAccess;
  const auto access = heap->QueryRangeAccess(first, first + 0xFFF);
  const bool readable = access == PageAccess::kReadOnly || access == PageAccess::kReadWrite ||
                        access == PageAccess::kExecuteReadOnly || access == PageAccess::kExecuteReadWrite;
  if (readable && epoch) t_pages[t_page_cursor++ % 16] = {heap, epoch, page};
  return readable;
}

struct GuestMemory {
  uint8_t* base;
  uint32_t Load32(uint32_t address) const { return REX_LOAD_U32(address); }
  uint16_t Load16(uint32_t address) const { return REX_LOAD_U16(address); }
  void Store32(uint32_t address, uint32_t value) { REX_STORE_U32(address, value); }
  bool Readable(uint32_t address, uint32_t bytes) const {
    if (!address || !bytes || uint64_t(address) + bytes > uint64_t(UINT32_MAX) + 1) return false;
    auto* runtime = rex::Runtime::instance();
    auto* memory = runtime ? runtime->memory() : nullptr;
    if (!memory) return false;
    const uint32_t end = uint32_t(uint64_t(address) + bytes - 1);
    for (uint32_t page = address >> 12; page <= (end >> 12); ++page) {
      if (!PageReadable(memory, page == (address >> 12) ? address : page << 12)) return false;
    }
    return true;
  }
};

// The pool header is read every call (2 loads); the 76-byte readability check only when the pool
// pointer differs from the last one this thread validated.
thread_local uint32_t t_checked_pool = 0;

PoolView Pool(const GuestMemory& m, uint32_t pool) {
  if (!pool) return PoolView{};
  if (pool != t_checked_pool) {
    if (!m.Readable(pool, quest_phys::kPoolBytes)) return PoolView{pool, 0, 0, false};
    t_checked_pool = pool;
  }
  return quest_phys::ReadPoolHeader(m, pool);
}

// The world's pool (*(*(0x831CD9C0) + 12)): the world global lies in the title image (always
// mapped); world+12 is checked readable once per world per thread (sub_8297CE78 itself reads it
// every frame).
thread_local uint32_t t_checked_world = 0;

PoolView WorldPoolView(const GuestMemory& m) {
  const uint32_t world = m.Load32(quest_phys::kWorldGlobal);
  if (!world) return PoolView{};
  if (world != t_checked_world) {
    if (!m.Readable(world + quest_phys::kWorldPool, 4)) return PoolView{};
    t_checked_world = world;
  }
  return Pool(m, m.Load32(world + quest_phys::kWorldPool));
}

// ---- mode, counters, log -----------------------------------------------------------------------
int64_t NowMs() {
  timespec ts{};
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return int64_t(ts.tv_sec) * 1000 + ts.tv_nsec / 1000000;
}

std::atomic<int> g_prop_mode{-1};       // debug.gta4.phys_guard: -1 = unset
std::atomic<int64_t> g_prop_next_ms{0};

// Read only on an event (never on the healthy path), the prop at most every 2 s.
bool Contain() {
  const int64_t now = NowMs();
  int64_t next = g_prop_next_ms.load(std::memory_order_relaxed);
  if (now >= next && g_prop_next_ms.compare_exchange_strong(next, now + 2000, std::memory_order_relaxed)) {
    char text[PROP_VALUE_MAX] = {};
    g_prop_mode.store(__system_property_get("debug.gta4.phys_guard", text) > 0 ? std::atoi(text) : -1,
                      std::memory_order_relaxed);
  }
  const int prop = g_prop_mode.load(std::memory_order_relaxed);
  return (prop >= 0 ? prop : REXCVAR_GET(gta4_quest_phys_guard)) == 1;
}

std::atomic<uint32_t> g_events[quest_phys::kKinds];
std::atomic<uint32_t> g_counters[quest_phys::kCounters];
// Per-path push / pop counts of the world pool (summary line only; not in the summary hash, so they
// alone never make a line). One cache line each: the three task workers push and pop concurrently.
struct alignas(64) PathCount {
  std::atomic<uint32_t> n{0};
};
PathCount g_paths[quest_phys::kPaths];
// Per-run maxima (summary line "| peak"; not in the summary hash). Relaxed max: a load, a CAS only
// when the value is larger.
PathCount g_peaks[quest_phys::kPeaks];
// sub_82998860: this thread's call already logged selfcol_full (re-armed at its final copies).
thread_local bool t_selfcol_reported = false;
// This thread's allocate ran GTA4_PhysAllocLocked (the generated-code patch): cleared by the sub_82952FD8
// hook before the title's allocate, set by the patch; still clear afterwards = an unpatched build.
thread_local bool t_alloc_checked = false;
std::atomic<int64_t> g_summary_next_ms{0};
std::atomic<uint64_t> g_summary_last{0};
std::atomic<bool> g_any_event{false};

uint64_t SummaryHash() {
  uint64_t h = 0;
  for (const auto& e : g_events) h = h * 1000003u + e.load(std::memory_order_relaxed);
  for (const auto& c : g_counters) h = h * 1000003u + c.load(std::memory_order_relaxed);
  return h;
}

// "phys-guard: ..." summary: at the first event, then at most every 5 s while event / containment
// counters change, every 60 s when they do not (polled from sub_8296E638 from the start, so a run
// without any event still shows the per-path push counts once a minute).
void MaybeSummary(bool force) {
  const int64_t now = NowMs();
  int64_t next = g_summary_next_ms.load(std::memory_order_relaxed);
  if (!force && now < next) return;
  const uint64_t hash = SummaryHash();
  const bool changed = hash != g_summary_last.load(std::memory_order_relaxed);
  if (!force && !changed && now < next + 55000) return;
  if (!g_summary_next_ms.compare_exchange_strong(next, now + 5000, std::memory_order_relaxed) && !force) return;
  g_summary_last.store(hash, std::memory_order_relaxed);
  char text[1700];
  size_t at = 0;
  auto add = [&](const char* name, unsigned value) {
    if (at >= sizeof(text)) return;
    const int n = std::snprintf(text + at, sizeof(text) - at, " %s=%u", name, value);
    if (n > 0) at += size_t(n);
  };
  at = size_t(std::snprintf(text, sizeof(text), "phys-guard: mode=%s events", Contain() ? "contain" : "diag"));
  for (int k = 0; k < quest_phys::kKinds; ++k) {
    add(quest_phys::kKindName[k], unsigned(g_events[k].load(std::memory_order_relaxed)));
  }
  if (at + 12 < sizeof(text)) at += size_t(std::snprintf(text + at, sizeof(text) - at, " | contained"));
  for (int c = 0; c < quest_phys::kCounters; ++c) {
    add(quest_phys::kCounterName[c], unsigned(g_counters[c].load(std::memory_order_relaxed)));
  }
  if (at + 12 < sizeof(text)) at += size_t(std::snprintf(text + at, sizeof(text) - at, " | paths"));
  for (int k = quest_phys::kPathSeed; k < quest_phys::kPaths; ++k) {
    add(quest_phys::kPathName[k], unsigned(g_paths[k].n.load(std::memory_order_relaxed)));
  }
  if (at + 12 < sizeof(text)) at += size_t(std::snprintf(text + at, sizeof(text) - at, " | peak"));
  for (int k = 0; k < quest_phys::kPeaks; ++k) {
    add(quest_phys::kPeakName[k], unsigned(g_peaks[k].n.load(std::memory_order_relaxed)));
  }
  __android_log_print(ANDROID_LOG_WARN, kTag, "%s", text);
}

// Counts one event; returns its number of this kind (log it when <= 16).
uint32_t Event(Kind kind) {
  const uint32_t n = g_events[kind].fetch_add(1, std::memory_order_relaxed) + 1;
  if (!g_any_event.exchange(true, std::memory_order_relaxed)) MaybeSummary(true);
  return n;
}

void ThreadName(char (&name)[17]) {
  name[0] = 0;
  prctl(PR_GET_NAME, name, 0, 0, 0);
  name[16] = 0;
}

// One line per logged event: the offending value and the root / manifold it came from (when there is
// one), then always (valid pool) the free count and the top three free-stack words.
void LogManifold(Kind kind, uint32_t number, const char* what, const Check& c, const GuestMemory& m,
                 const PoolView& p, uint32_t root, uint32_t guest_lr) {
  char thread[17];
  ThreadName(thread);
  char fields[400] = "-";
  int at = 0;
  if (root && !m.Readable(root, quest_phys::kManifoldBytes)) {
    at = std::snprintf(fields, sizeof(fields), "root unreadable");
  } else if (root) {
    auto w = [&](uint32_t off) { return unsigned(m.Load32(root + off)); };
    auto h = [&](uint32_t off) { return unsigned(m.Load16(root + off)); };
    at = std::snprintf(fields, sizeof(fields),
                       "+124=%d +1184=%d +100=%d +108=%d +52=%08X +56=%08X table=%08X,%08X,%08X,%08X "
                       "u16@648=%04X,%04X,%04X,%04X keys@128=%04X,%04X,%04X,%04X",
                       int(w(124)), int(w(1184)), int(w(100)), int(w(108)), w(52), w(56), w(648), w(652), w(656),
                       w(660), h(648), h(650), h(652), h(654), h(128), h(130), h(132), h(134));
  }
  if (at < 0 || size_t(at) >= sizeof(fields)) at = int(sizeof(fields)) - 1;
  if (p.valid && size_t(at) + 1 < sizeof(fields)) {
    const uint32_t free = m.Load32(p.pool + quest_phys::kPoolFree);
    const uint32_t stack = m.Load32(p.pool + quest_phys::kPoolStack);
    unsigned top[3] = {0, 0, 0};
    for (uint32_t k = 1; k <= 3; ++k) {
      if (free >= k && free - k < p.capacity && m.Readable(stack + 4u * (free - k), 4)) {
        top[k - 1] = m.Load32(stack + 4u * (free - k));
      }
    }
    std::snprintf(fields + at, sizeof(fields) - size_t(at), "%sfree=%u stack[free-1..free-3]=%08X,%08X,%08X",
                  at ? " " : "", unsigned(free), top[0], top[1], top[2]);
  }
  __android_log_print(ANDROID_LOG_WARN, kTag,
                      "phys-guard: %s #%u %s %s=%08X slot=%d root=%08X %s pool=%08X base=%08X n=%u "
                      "thread='%s'/%d lr=%08X",
                      quest_phys::kKindName[kind], unsigned(number), what,
                      quest_phys::ReasonName(c.reason), unsigned(c.value), int(c.index), unsigned(root), fields,
                      unsigned(p.pool), unsigned(p.base), unsigned(p.capacity), thread, int(gettid()),
                      unsigned(guest_lr));
}

// The installed free-entry tracker (diagnostic). A replaced one (new pool) is leaked on purpose:
// another thread may still hold it.
std::atomic<quest_phys::FreeTracker*> g_tracker{nullptr};

// The guest environment of phys_guard_hooks.h. The pool lock is the guest critical section at
// pool+12 (sub_8285FF50 enters it when its first word is set; the Xbox critical section is
// recursive, so the original taking it again inside is fine). ctx is saved / restored around every
// guest call the guard makes, so the original that runs afterwards sees its own arguments.
struct HookEnv {
  PPCContext* ctx;
  uint8_t* base;
  void (*orig)(PPCContext&, uint8_t*);
  uint32_t lr;
  GuestMemory m;
  uint32_t held_cs = 0;

  HookEnv(PPCContext* c, uint8_t* b, void (*o)(PPCContext&, uint8_t*), uint32_t guest_lr)
      : ctx(c), base(b), orig(o), lr(guest_lr), m{b} {}
  GuestMemory& mem() { return m; }
  PoolView pool(uint32_t pool) { return Pool(m, pool); }
  PoolView world_pool() { return WorldPoolView(m); }
  bool contain() { return Contain(); }
  // ctx null (the walk and inline-push entry points): no lock taken; the inline pushes run under the
  // title's own pool lock already.
  void lock(uint32_t pool) {
    held_cs = 0;
    if (!ctx || !pool) return;
    const uint32_t cs = pool + quest_phys::kPoolLock;
    if (!REX_LOAD_U32(cs)) return;
    const PPCContext saved = *ctx;
    ctx->r3.u64 = cs;
    __imp__RtlEnterCriticalSection(*ctx, base);
    *ctx = saved;
    held_cs = cs;
  }
  void unlock(uint32_t) {
    if (!held_cs) return;
    const PPCContext saved = *ctx;
    ctx->r3.u64 = held_cs;
    __imp__RtlLeaveCriticalSection(*ctx, base);
    *ctx = saved;
    held_cs = 0;
  }
  uint32_t original() {
    orig(*ctx, base);
    return ctx->r3.u32;
  }
  void reset_manifold(uint32_t manifold) {
    const PPCContext saved = *ctx;
    ctx->r3.u64 = manifold;
    sub_8296DB98(*ctx, base);
    *ctx = saved;
  }
  void event(Kind kind, const char* what, const Check& c, const PoolView& p, uint32_t root) {
    const uint32_t number = Event(kind);
    if (number <= 16) LogManifold(kind, number, what, c, m, p, root, lr);
    MaybeSummary(false);
  }
  void count(Counter c, uint32_t n) {
    if (n) g_counters[c].fetch_add(n, std::memory_order_relaxed);
  }
  void tally(quest_phys::Path path, uint32_t n) {
    if (n) g_paths[path].n.fetch_add(n, std::memory_order_relaxed);
  }
  void peak(quest_phys::Peak k, uint32_t v) {
    std::atomic<uint32_t>& a = g_peaks[k].n;
    uint32_t current = a.load(std::memory_order_relaxed);
    while (v > current && !a.compare_exchange_weak(current, v, std::memory_order_relaxed)) {
    }
  }
  bool& selfcol_reported() { return t_selfcol_reported; }
  bool& alloc_checked() { return t_alloc_checked; }
  quest_phys::FreeTracker* tracker() { return g_tracker.load(std::memory_order_acquire); }
  // Installs a fresh tracker unless another thread already installed one for the same pool.
  quest_phys::FreeTracker* install(quest_phys::FreeTracker* fresh) {
    quest_phys::FreeTracker* current = g_tracker.load(std::memory_order_acquire);
    while (!(current && current->SamePool(*fresh))) {
      if (g_tracker.compare_exchange_weak(current, fresh, std::memory_order_acq_rel)) return fresh;
    }
    delete fresh;
    return current;
  }
};

}  // namespace

// ---- sub_8297CE78 child walks ------------------------------------------------------------------
// Called by GTA4_StaleChildGuard (walk 2) / GTA4_StaleChildGuardFirstWalk (walk 1) after their own
// readable test passed: root = the table base (r11 = entry + 48), index = the table slot. True = the
// title's code uses the child as today; false = the caller takes the same path as for a stale child.
// state (quest_phys::ChildState): 0 = a live child (the stale guard's readable test passed), 1 = a null
// child (walk 1, slot 0 only), 2 = a stale child (slot 0 only): the root is checked first either way.
extern "C" bool GTA4_PhysChildCheck(uint32_t child, uint32_t root, uint32_t index, int walk, int state) {
  auto* runtime = rex::Runtime::instance();
  if (!runtime) return state != quest_phys::kChildStale;
  HookEnv e(nullptr, runtime->virtual_membase(), nullptr, 0x8297CE78u);
  return quest_phys::WalkChild(e, child, root, index, walk, quest_phys::ChildState(state));
}

// The walks' next-slot test (generated-code patch, called only when the next slot index is >= 130):
// true = on to the next root (the title's own path), false = the title goes on.
extern "C" bool GTA4_PhysWalkBound(uint32_t root, uint32_t next_index, int walk) {
  auto* runtime = rex::Runtime::instance();
  if (!runtime) return false;
  HookEnv e(nullptr, runtime->virtual_membase(), nullptr, 0x8297CE78u);
  return quest_phys::WalkBound(e, root, next_index, walk);
}

// ---- sub_8296E638 (refresh contact points; only caller sub_8297CE78, main thread) ---------------
extern "C" void sub_8296E638(PPCContext& ctx, uint8_t* base) {
  HookEnv e(&ctx, base, __imp__sub_8296E638, uint32_t(ctx.lr));
  quest_phys::Refresh(e, ctx.r3.u32);
  // (the periodic summary, polled here: every 4096th call reads the clock)
  static thread_local uint32_t calls = 0;
  if (!(++calls & 4095u)) MaybeSummary(false);
}

// ---- inlined free-stack pushes (generated-code patch, tools/apply_generated_patches.py) ----------
// Called after the title entered the pool lock, before its stwx: true = the title pushes
// manifold - 48 as today; false = it skips the push (contained). pool = r30 / r31, manifold = the child
// (r26 / r29), root = the root it comes from (r22 / r27), site = the stwx address.
// site kSitePushOne: sub_8293FC88's own push, the same wrap (PHYS-2); it has no root, so its patch
// passes the caller's return address (the saved lr at r1 + 104) in `root`: the event lines name the
// caller, as the release / allocate lines do.
extern "C" bool GTA4_PhysInlinePush(uint32_t pool, uint32_t manifold, uint32_t root, uint32_t site) {
  quest_phys::Path by;
  if (site == quest_phys::kSitePushOne) {
    auto* runtime = rex::Runtime::instance();
    if (!runtime) return true;
    HookEnv e(nullptr, runtime->virtual_membase(), nullptr, root ? root : site);
    return quest_phys::PushOne(e, pool, manifold);
  } else if (site == quest_phys::kSiteInlineSelfCol) {
    by = quest_phys::kPathInlineSelfCol;
  } else if (site == quest_phys::kSiteInlineProbe) {
    by = quest_phys::kPathInlineProbe;
  } else {
    // a patch / header mismatch (test_apply_generated_patches.py binds them): the push runs unguarded
    static std::atomic<bool> warned{false};
    if (!warned.exchange(true, std::memory_order_relaxed)) {
      __android_log_print(ANDROID_LOG_ERROR, kTag,
                          "phys-guard: GTA4_PhysInlinePush from an unknown site %08X: that push is NOT guarded",
                          unsigned(site));
    }
    return true;
  }
  auto* runtime = rex::Runtime::instance();
  if (!runtime) return true;
  HookEnv e(nullptr, runtime->virtual_membase(), nullptr, site);
  return quest_phys::InlinePush(e, pool, manifold, root, by);
}

// ---- sub_82998860 self-collision bound + peak (generated-code patch) ------------------------------
// At the pair-loop top, called only when the child count (r1+84) has reached 130: true = leave the
// pair loop by the title's own end-of-list exit (contained); false = go on. root = r22, collider = r21,
// pair_index = r1+88.
extern "C" bool GTA4_PhysSelfColFull(uint32_t root, uint32_t collider, uint32_t count, uint32_t pair_index) {
  auto* runtime = rex::Runtime::instance();
  if (!runtime) return false;
  HookEnv e(nullptr, runtime->virtual_membase(), nullptr, quest_phys::kSiteSelfColLoop);
  return quest_phys::SelfColFull(e, root, collider, count, pair_index);
}

// Before the final copies, every call (r30 = the new count, r1+88 = pairs visited): two relaxed
// maxima on the healthy path; an event only above 130.
extern "C" void GTA4_PhysSelfColDone(uint32_t root, uint32_t collider, uint32_t count, uint32_t pairs_seen) {
  auto* runtime = rex::Runtime::instance();
  if (!runtime) return;
  HookEnv e(nullptr, runtime->virtual_membase(), nullptr, quest_phys::kSiteSelfColCopies);
  quest_phys::SelfColDone(e, root, collider, count, pairs_seen);
}

// ---- sub_829A34A8 null allocate (generated-code patch) ---------------------------------------------
// Called only when its allocate returned 0: true = the title's no-result exit (r3 = 0), false = go on.
extern "C" bool GTA4_PhysAllocNull(uint32_t site) {
  if (site != quest_phys::kSiteAllocNull) {
    // a patch / header mismatch (test_apply_generated_patches.py binds them): the title goes on
    static std::atomic<bool> warned{false};
    if (!warned.exchange(true, std::memory_order_relaxed)) {
      __android_log_print(ANDROID_LOG_ERROR, kTag,
                          "phys-guard: GTA4_PhysAllocNull from an unknown site %08X: that null is NOT guarded",
                          unsigned(site));
    }
    return false;
  }
  auto* runtime = rex::Runtime::instance();
  if (!runtime) return false;
  HookEnv e(nullptr, runtime->virtual_membase(), nullptr, site);
  return quest_phys::AllocNull(e);
}

// ---- sub_8296DA90 (pool release: r3 pool, r4 entry; generated-code patch) -------------------------
// Called right after the title entered the pool lock, before its first read of the entry; lr = the
// caller's return address (the title's saved lr at r1 + 104). True = the title releases as today;
// false = the contained release was done here, the title goes to its unlock. lr also picks the
// own-children release of sub_8296E288 (kSiteAddContactRelease).
extern "C" bool GTA4_PhysReleaseLocked(uint32_t pool, uint32_t entry, uint32_t lr) {
  auto* runtime = rex::Runtime::instance();
  if (!runtime) return true;
  HookEnv e(nullptr, runtime->virtual_membase(), nullptr, lr);
  return quest_phys::Release(e, pool, entry, lr);
}

// ---- sub_82952FD8 (pool allocate: r3 pool, r4 force) -------------------------------------------
// The check of the top under the title's lock (generated-code patch right after its lock call, before
// its free / reserve / top reads); lr = the caller's return address (saved lr at r1 + 104).
extern "C" void GTA4_PhysAllocLocked(uint32_t pool, uint32_t lr) {
  auto* runtime = rex::Runtime::instance();
  if (!runtime) return;
  HookEnv e(nullptr, runtime->virtual_membase(), nullptr, lr);
  quest_phys::AllocLocked(e, pool);
}

// The function hook: the free-entry tracker (diagnostic) around the title's allocate.
extern "C" void sub_82952FD8(PPCContext& ctx, uint8_t* base) {
  HookEnv e(&ctx, base, __imp__sub_82952FD8, uint32_t(ctx.lr));
  quest_phys::Alloc(e, ctx.r3.u32);
}

// ---- sub_8296E288 (add a contact: r3 manifold, r4 contact; diagnostic only) --------------------
extern "C" void sub_8296E288(PPCContext& ctx, uint8_t* base) {
  HookEnv e(&ctx, base, __imp__sub_8296E288, uint32_t(ctx.lr));
  quest_phys::AddContact(e, ctx.r3.u32);
}
