// sub_8296E480(owner r3, out r4) copies the world matrix of the object at
// owner+56 into out, following object->[4]->[12] to a type check and a
// skeleton query; with no object it writes an identity matrix instead. The
// title frees such objects on another thread while this one still holds the
// owner, a race the console's timing hid: the faster renderer exposes it as
// a crash on an unmapped page inside this function. When the object's
// pointer chain no longer leads to mapped memory, take the title's own
// no-object path rather than fault.
#include <android/log.h>

#include <atomic>
#include <cstdint>

#include <rex/cvar.h>
#include <rex/runtime.h>

#include "gta4_init.h"

REXCVAR_DEFINE_BOOL(gta4_stale_object_guard, true, "GTA IV/Stability",
                    "Treat an object whose pointers lead to unmapped memory as absent in "
                    "sub_8296E480, sub_8296E310, sub_8297CE78 (both child walks), sub_82477E30, "
                    "sub_829530F8, sub_82953158 and sub_829546B0 instead of crashing");

namespace {

std::atomic<uint64_t> g_stale_objects{0};

// Recently confirmed readable 4 KB pages, valid while their heap's access
// epoch is unchanged (it reads 0 during a mutation and moves after it).
struct ReadablePage {
  const void* heap = nullptr;
  uint64_t epoch = 0;
  uint32_t page = UINT32_MAX;
};
thread_local ReadablePage t_readable_pages[16];
thread_local uint32_t t_readable_cursor = 0;

bool PageReadable(rex::memory::Memory* memory, uint32_t address) {
  auto* heap = memory->LookupHeap(address);
  if (!heap) return false;
  const uint64_t epoch = heap->access_epoch();
  const uint32_t page = address >> 12;
  for (const ReadablePage& cached : t_readable_pages) {
    if (cached.page == page && cached.heap == heap && cached.epoch == epoch && epoch) return true;
  }
  const uint32_t first = page << 12;
  using rex::memory::PageAccess;
  const auto access = heap->QueryRangeAccess(first, first + 0xFFF);
  const bool readable = access == PageAccess::kReadOnly || access == PageAccess::kReadWrite ||
                        access == PageAccess::kExecuteReadOnly ||
                        access == PageAccess::kExecuteReadWrite;
  if (readable && epoch) {
    t_readable_pages[t_readable_cursor++ % 16] = {heap, epoch, page};
  }
  return readable;
}

bool Readable(uint32_t address, uint32_t bytes) {
  if (!address || !bytes || uint64_t(address) + bytes > uint64_t(UINT32_MAX) + 1) return false;
  auto* runtime = rex::Runtime::instance();
  auto* memory = runtime ? runtime->memory() : nullptr;
  if (!memory) return false;
  const uint32_t end = uint32_t(uint64_t(address) + bytes - 1);
  if (!PageReadable(memory, address)) return false;
  return (end >> 12) == (address >> 12) || PageReadable(memory, end);
}

}  // namespace

// Both copy routines share one layout: owner+object_offset -> object (matrix
// at +16, link at +4), link+12 -> typed object (type byte at +4), owner+
// table_offset read for the skeleton query. Returns false (after writing the
// title's no-object identity) when that chain no longer leads to mapped
// memory; true when the original should run.
static bool GuardedMatrixCopy(PPCContext& ctx, uint8_t* base, uint32_t object_offset,
                       uint32_t table_offset, const char* name) {
  if (!REXCVAR_GET(gta4_stale_object_guard)) return true;
  const uint32_t owner = ctx.r3.u32;
  const uint32_t out = ctx.r4.u32;
  bool valid = Readable(owner + object_offset, 4) && Readable(owner + table_offset, 4) &&
               Readable(out, 64);
  const uint32_t object = valid ? REX_LOAD_U32(owner + object_offset) : 0;
  if (valid && object) {
    valid = Readable(object, 80);
    const uint32_t link = valid ? REX_LOAD_U32(object + 4) : 0;
    valid = valid && Readable(link + 12, 4);
    const uint32_t typed = valid ? REX_LOAD_U32(link + 12) : 0;
    valid = valid && Readable(typed + 4, 1);
  }
  if (valid) return true;
  const uint64_t count = g_stale_objects.fetch_add(1, std::memory_order_relaxed) + 1;
  if (count <= 8 || !(count % 1024)) {
    __android_log_print(ANDROID_LOG_WARN, "gta4-quest",
                        "stale-object-guard: #%llu %s owner=%08X object=%08X out=%08X",
                        static_cast<unsigned long long>(count), name, owner, object, out);
  }
  if (Readable(out, 64)) {
    // The title's no-object path: identity rotation, zero translation, with
    // its 1.0/0.0 constants read from the same addresses (lis -32256).
    const uint32_t one = REX_LOAD_U32(0x82000000u + 3400);
    const uint32_t zero = REX_LOAD_U32(0x82000000u + 2612);
    const uint32_t layout[9][2] = {{0, one},  {4, zero},  {8, zero},  {16, zero}, {20, one},
                                   {24, zero}, {32, zero}, {36, zero}, {40, one}};
    for (const auto& [offset, bits] : layout) REX_STORE_U32(out + offset, bits);
    for (uint32_t offset = 48; offset < 64; offset += 4) REX_STORE_U32(out + offset, 0);
  }
  return false;
}

static void LogStaleChild(const char* site, uint32_t child) {
  const uint64_t count = g_stale_objects.fetch_add(1, std::memory_order_relaxed) + 1;
  if (count <= 8 || !(count % 1024)) {
    __android_log_print(ANDROID_LOG_WARN, "gta4-quest",
                        "stale-object-guard: #%llu %s child=%08X",
                        static_cast<unsigned long long>(count), site, child);
  }
}

// sub_8297CE78 walks an object's child table (object+48+648+i*4) and reads the
// child's words at +100 and +108 straight away: the same freed-object race, a
// crash with the game standing still. The edit that tools/apply_generated_patches.py makes in the
// generated code asks here and, for a child that no longer leads to mapped memory, takes the title's
// empty-table path. This covers only the second walk (`lwzx r24` at 0x8297D524); the first walk has
// GTA4_StaleChildGuardFirstWalk below.
//
// Both guards also get the root manifold (the table base r11) and the slot index, and a child that
// passes the readable test is then checked against the manifold pool by GTA4_PhysChildCheck
// (quest/phys/gta4_phys_guard.cpp: entry boundary, contact count 0..6; diagnostics always,
// containment = the same stale-child path when gta4_quest_phys_guard is 1). A healthy child passes
// both and runs unchanged.
// at slot 0 the root's child count (+124 <= 130) is checked before any early return here - a stale
// (or, first walk, null) child at slot 0 still goes to GTA4_PhysChildCheck with its state, which
// checks the root and then answers as this guard would. Before, a root with +124 > 130 and a bad
// table[0] was never bounded. (The slots past the table are kept out by GTA4_PhysWalkBound at the
// loops' next-slot test, a generated-code patch.)
extern "C" bool GTA4_PhysChildCheck(uint32_t child, uint32_t root, uint32_t index, int walk, int state);

extern "C" bool GTA4_StaleChildGuard(uint32_t child, uint32_t root, uint32_t index) {
  if (REXCVAR_GET(gta4_stale_object_guard) && !Readable(child + 100, 12)) {
    LogStaleChild("sub_8297CE78", child);
    if (index) return false;
    return GTA4_PhysChildCheck(child, root, index, 2, 2);  // the root first; false (stale)
  }
  return GTA4_PhysChildCheck(child, root, index, 2, 0);
}

// Seen on the Main XThread while driving: SIGSEGV at __imp__sub_8297CE78+0x974 reading guest 0x7C6 = child
// 00000762 + 100. That is sub_8297CE78's *first* child-table walk (guest 0x8297D1C8..0x8297D410): it loads child =
// *(r26+48+648+r25*4) with `lwzx r27` at 0x8297D254 and, when it is not null, reads its +100 / +108 / +1184 at
// 0x8297D274.. -- the same table, the same freed-object / small-integer garbage as the second walk above, but this
// load had no guard (only the second walk's `lwzx r24` at 0x8297D524 was edited). The title's own code skips a
// null child here (beq to 0x8297D410: the next child), so the edit in tools/apply_generated_patches.py zeroes a
// child that does not lead to mapped memory. A readable child runs unchanged.
extern "C" bool GTA4_StaleChildGuardFirstWalk(uint32_t child, uint32_t root, uint32_t index) {
  if (!child) {  // the title's own null-child path (after the root check at slot 0)
    if (index) return true;
    return GTA4_PhysChildCheck(child, root, index, 1, 1);
  }
  if (REXCVAR_GET(gta4_stale_object_guard) && !(Readable(child + 100, 12) && Readable(child + 1184, 4))) {
    LogStaleChild("sub_8297CE78 first walk", child);
    if (index) return false;
    return GTA4_PhysChildCheck(child, root, index, 1, 2);  // the root first; false (stale)
  }
  return GTA4_PhysChildCheck(child, root, index, 1, 0);
}

extern "C" void sub_8296E480(PPCContext& ctx, uint8_t* base) {
  if (GuardedMatrixCopy(ctx, base, 56, 112, "sub_8296E480")) __imp__sub_8296E480(ctx, base);
}

// Same routine for the object at owner+52 (table at owner+104).
extern "C" void sub_8296E310(PPCContext& ctx, uint8_t* base) {
  if (GuardedMatrixCopy(ctx, base, 52, 104, "sub_8296E310")) __imp__sub_8296E310(ctx, base);
}

// sub_82477EF0 walks the title's global entity list every frame and calls
// sub_82477E30 for each entity's children (entity+652+i*4), the table
// sub_8297CE78 reads. A collision left small integers in it (child=00000B32,
// then 00000002): sub_8297CE78's guard took its empty path, and sub_82477E30
// then faulted reading the child's +52. A child that does not lead to mapped
// memory is skipped; the next frame walks the table again.
extern "C" void sub_82477E30(PPCContext& ctx, uint8_t* base) {
  const uint32_t child = ctx.r3.u32;
  if (!REXCVAR_GET(gta4_stale_object_guard) || Readable(child + 52, 8)) {
    __imp__sub_82477E30(ctx, base);
    return;
  }
  const uint64_t count = g_stale_objects.fetch_add(1, std::memory_order_relaxed) + 1;
  if (count <= 8 || !(count % 1024)) {
    __android_log_print(ANDROID_LOG_WARN, "gta4-quest",
                        "stale-object-guard: #%llu sub_82477E30 child=%08X",
                        static_cast<unsigned long long>(count), child);
  }
}

// sub_829530F8 takes owner r3, loads object = *(owner+4) and, when it is not null, calls through the object's vtable
// at +96 -- the vtable word was 0 (a freed object, the same race as the guards above), so the call read guest 0x60 and
// the process died with SIGSEGV (no tombstone). Its twin sub_82953158 calls through +104. A non-null object whose
// vtable word is 0 or whose vtable slot is unreadable takes the title's own null-object path (r3 = 0, return).
static bool StaleVtableCall(PPCContext& ctx, uint8_t* base, uint32_t slot, const char* name) {
  if (!REXCVAR_GET(gta4_stale_object_guard)) return false;
  const uint32_t owner = ctx.r3.u32;
  if (!Readable(owner + 4, 4)) return false;  // (the original faults the same way: not this race)
  const uint32_t object = REX_LOAD_U32(owner + 4);
  if (!object) return false;  // the title's null path runs in the original
  const uint32_t vtable = Readable(object, 4) ? REX_LOAD_U32(object) : 0;
  if (vtable && Readable(vtable + slot, 4) && REX_LOAD_U32(vtable + slot)) return false;
  const uint64_t count = g_stale_objects.fetch_add(1, std::memory_order_relaxed) + 1;
  if (count <= 8 || !(count % 1024)) {
    __android_log_print(ANDROID_LOG_WARN, "gta4-quest",
                        "stale-object-guard: #%llu %s owner=%08X object=%08X vtable=%08X",
                        static_cast<unsigned long long>(count), name, owner, object, vtable);
  }
  ctx.r3.u64 = 0;  // as the title's null-object branch leaves it
  return true;
}

extern "C" void sub_829530F8(PPCContext& ctx, uint8_t* base) {
  if (!StaleVtableCall(ctx, base, 96, "sub_829530F8")) __imp__sub_829530F8(ctx, base);
}

extern "C" void sub_82953158(PPCContext& ctx, uint8_t* base) {
  if (!StaleVtableCall(ctx, base, 104, "sub_82953158")) __imp__sub_82953158(ctx, base);
}

// sub_829546B0's fast path (r4 == r5) looks an object up in a table -- object = (*(*(owner+4)+128))[*(u16*)(r4+8)] --
// and calls its vtable +28. The table slot held 0 (an object removed while this worker thread walked the pairs: the
// same race as the guards above), and the vtable read at guest 0 killed the process. Both callers (sub_82954A98's
// loop, sub_829A3xxx) ignore r3 afterwards; a missing object skips the call (its output is left untouched), as the
// other guards here do.
extern "C" void sub_829546B0(PPCContext& ctx, uint8_t* base) {
  if (REXCVAR_GET(gta4_stale_object_guard) && ctx.r4.u32 == ctx.r5.u32) {
    const uint32_t owner = ctx.r3.u32, key = ctx.r4.u32;
    uint32_t object = 0, vtable = 0;
    bool ok = Readable(owner + 4, 4) && Readable(key + 8, 2);
    const uint32_t holder = ok ? REX_LOAD_U32(owner + 4) : 0;
    ok = ok && Readable(holder + 128, 4);
    const uint32_t table = ok ? REX_LOAD_U32(holder + 128) : 0;
    const uint32_t slot = ok ? table + (uint32_t(REX_LOAD_U16(key + 8)) << 2) : 0;
    ok = ok && Readable(slot, 4);
    if (ok) object = REX_LOAD_U32(slot);
    ok = ok && object && Readable(object, 4);
    if (ok) vtable = REX_LOAD_U32(object);
    ok = ok && vtable && Readable(vtable + 28, 4) && REX_LOAD_U32(vtable + 28);
    if (!ok) {
      const uint64_t count = g_stale_objects.fetch_add(1, std::memory_order_relaxed) + 1;
      if (count <= 8 || !(count % 1024)) {
        __android_log_print(ANDROID_LOG_WARN, "gta4-quest",
                            "stale-object-guard: #%llu sub_829546B0 owner=%08X key=%08X object=%08X vtable=%08X",
                            static_cast<unsigned long long>(count), owner, key, object, vtable);
      }
      return;
    }
  }
  __imp__sub_829546B0(ctx, base);
}
