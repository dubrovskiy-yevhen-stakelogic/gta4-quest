// Who holds the GPU memory. setprop debug.gta4.mem_census 1 BEFORE the launch wraps vkAllocateMemory / vkFreeMemory and
// prints every 10 s, per calling place, the live bytes and allocations (logcat tag GTA4MemCensus; the numbers are
// offsets into the library, for llvm-symbolizer). Without the property nothing is wrapped.
#pragma once
#if defined(__ANDROID__)
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <map>
#include <mutex>
#include <thread>
#include <string>
#include <unordered_map>
#include <vector>
#include <android/log.h>
#include <dlfcn.h>
#include <link.h>
#include <sys/mman.h>
#include <unistd.h>
#include <sys/system_properties.h>
#include <unwind.h>
#include <vulkan/vulkan_core.h>

namespace quest_mem_census {
constexpr int kDepth = 5;
using Site = std::array<uintptr_t, kDepth>;
struct Live { Site site; VkDeviceSize size; };
struct State {
  PFN_vkAllocateMemory allocate = nullptr;
  PFN_vkFreeMemory free = nullptr;
  std::mutex mutex;
  std::unordered_map<uint64_t, Live> live;
};
inline State& S() { static State* s = new State; return *s; }

inline Site Here() {
  struct Walk { Site site{}; int skip = 2, n = 0; } walk;
  _Unwind_Backtrace([](_Unwind_Context* c, void* p) -> _Unwind_Reason_Code {
    auto& w = *static_cast<Walk*>(p);
    if (w.skip > 0) { --w.skip; return _URC_NO_REASON; }
    if (w.n == kDepth) return _URC_END_OF_STACK;
    const uintptr_t pc = _Unwind_GetIP(c);
    Dl_info info{};
    w.site[size_t(w.n++)] = pc && dladdr(reinterpret_cast<void*>(pc), &info) ? pc - uintptr_t(info.dli_fbase) : 0;
    return _URC_NO_REASON;
  }, &walk);
  return walk.site;
}

inline VKAPI_ATTR VkResult VKAPI_CALL Allocate(VkDevice d, const VkMemoryAllocateInfo* info,
                                               const VkAllocationCallbacks* callbacks, VkDeviceMemory* out) {
  const VkResult r = S().allocate(d, info, callbacks, out);
  if (r == VK_SUCCESS) {
    const Site site = Here();
    std::lock_guard lock(S().mutex);
    S().live[uint64_t(*out)] = {site, info->allocationSize};
  }
  return r;
}

inline VKAPI_ATTR void VKAPI_CALL Free(VkDevice d, VkDeviceMemory memory, const VkAllocationCallbacks* callbacks) {
  {
    std::lock_guard lock(S().mutex);
    S().live.erase(uint64_t(memory));
  }
  S().free(d, memory, callbacks);
}

// The driver's own blocks (not from vkAllocateMemory) of 4 MB and more: its mmap calls are routed through here (the
// import slots of the graphics libraries are patched) and printed with the call stack as library+offset.
inline void* DriverMmap(void* at, size_t size, int prot, int flags, int fd, off64_t offset) {
  void* const r = mmap64(at, size, prot, flags, fd, offset);
  if (fd >= 0 && size >= (4u << 20)) {
    struct Walk { std::string text; int skip = 1, n = 0; } walk;
    _Unwind_Backtrace([](_Unwind_Context* c, void* p) -> _Unwind_Reason_Code {
      auto& w = *static_cast<Walk*>(p);
      if (w.skip > 0) { --w.skip; return _URC_NO_REASON; }
      if (w.n++ == 24) return _URC_END_OF_STACK;
      const uintptr_t pc = _Unwind_GetIP(c);
      Dl_info info{};
      char line[64];
      if (pc && dladdr(reinterpret_cast<void*>(pc), &info) && info.dli_fname) {
        const char* slash = nullptr;
        for (const char* f = info.dli_fname; *f; ++f) if (*f == '/') slash = f;
        std::snprintf(line, sizeof(line), " %.22s+%zx", slash ? slash + 1 : info.dli_fname,
                      size_t(pc - uintptr_t(info.dli_fbase)));
        w.text += line;
      } else {
        w.text += " ?";
      }
      return _URC_NO_REASON;
    }, &walk);
    __android_log_print(ANDROID_LOG_WARN, "GTA4MemCensus", "driver-map %zu KiB%s", size >> 10, walk.text.c_str());
  }
  return r;
}

inline int PatchLibrary(dl_phdr_info* info, size_t, void* count) {
  const std::string name = info->dlpi_name ? info->dlpi_name : "";
  if (name.find("libgsl") == std::string::npos && name.find("adreno") == std::string::npos) return 0;
  const ElfW(Dyn)* dyn = nullptr;
  for (int i = 0; i < info->dlpi_phnum; ++i)
    if (info->dlpi_phdr[i].p_type == PT_DYNAMIC)
      dyn = reinterpret_cast<const ElfW(Dyn)*>(info->dlpi_addr + info->dlpi_phdr[i].p_vaddr);
  if (!dyn) return 0;
  const ElfW(Sym)* symbols = nullptr;
  const char* strings = nullptr;
  const ElfW(Rela)* tables[2] = {};
  size_t sizes[2] = {};
  for (; dyn->d_tag != DT_NULL; ++dyn) {
    const uintptr_t at = info->dlpi_addr + dyn->d_un.d_ptr;
    if (dyn->d_tag == DT_SYMTAB) symbols = reinterpret_cast<const ElfW(Sym)*>(at);
    if (dyn->d_tag == DT_STRTAB) strings = reinterpret_cast<const char*>(at);
    if (dyn->d_tag == DT_JMPREL) tables[0] = reinterpret_cast<const ElfW(Rela)*>(at);
    if (dyn->d_tag == DT_PLTRELSZ) sizes[0] = dyn->d_un.d_val;
    if (dyn->d_tag == DT_RELA) tables[1] = reinterpret_cast<const ElfW(Rela)*>(at);
    if (dyn->d_tag == DT_RELASZ) sizes[1] = dyn->d_un.d_val;
  }
  if (!symbols || !strings) return 0;
  for (int t = 0; t < 2; ++t) {
    for (size_t i = 0; tables[t] && i < sizes[t] / sizeof(ElfW(Rela)); ++i) {
      const auto& r = tables[t][i];
      const uint32_t symbol = uint32_t(ELF64_R_SYM(r.r_info));
      const uint32_t type = uint32_t(ELF64_R_TYPE(r.r_info));
      if (!symbol || (type != R_AARCH64_JUMP_SLOT && type != R_AARCH64_GLOB_DAT)) continue;
      const std::string what = strings + symbols[symbol].st_name;
      if (what != "mmap" && what != "mmap64") continue;
      const uintptr_t slot = info->dlpi_addr + r.r_offset;
      const uintptr_t page = uintptr_t(sysconf(_SC_PAGESIZE));
      if (mprotect(reinterpret_cast<void*>(slot & ~(page - 1)), page, PROT_READ | PROT_WRITE) != 0) continue;
      *reinterpret_cast<void**>(slot) = reinterpret_cast<void*>(&DriverMmap);
      mprotect(reinterpret_cast<void*>(slot & ~(page - 1)), page, PROT_READ);
      ++*static_cast<int*>(count);
      __android_log_print(ANDROID_LOG_WARN, "GTA4MemCensus", "driver-map hook: %s %s", name.c_str(), what.c_str());
    }
  }
  return 0;
}

inline void Print() {
  std::map<Site, std::pair<uint64_t, uint32_t>> by_site;
  uint64_t total = 0;
  size_t count = 0;
  {
    std::lock_guard lock(S().mutex);
    count = S().live.size();
    for (const auto& [memory, a] : S().live) {
      auto& e = by_site[a.site];
      e.first += a.size;
      ++e.second;
      total += a.size;
    }
  }
  std::vector<std::pair<Site, std::pair<uint64_t, uint32_t>>> rows(by_site.begin(), by_site.end());
  std::sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) { return a.second.first > b.second.first; });
  __android_log_print(ANDROID_LOG_WARN, "GTA4MemCensus", "total %llu KiB in %zu allocations, %zu sites",
                      (unsigned long long)(total >> 10), count, rows.size());
  for (size_t i = 0; i < rows.size() && i < 100; ++i) {
    const auto& [site, sum] = rows[i];
    __android_log_print(ANDROID_LOG_WARN, "GTA4MemCensus", "site %zu %llu KiB n=%u 0x%zx 0x%zx 0x%zx 0x%zx 0x%zx", i,
                        (unsigned long long)(sum.first >> 10), sum.second, size_t(site[0]), size_t(site[1]),
                        size_t(site[2]), size_t(site[3]), size_t(site[4]));
  }
}

// dfn: the device function table. Call once, before anything copies the two pointers.
template <typename Dfn>
void Install(Dfn& dfn) {
  char value[PROP_VALUE_MAX] = {};
  if (__system_property_get("debug.gta4.mem_census", value) <= 0 || value[0] != '1' || S().allocate) return;
  S().allocate = dfn.vkAllocateMemory;
  S().free = dfn.vkFreeMemory;
  dfn.vkAllocateMemory = Allocate;
  dfn.vkFreeMemory = Free;
  int hooks = 0;
  dl_iterate_phdr(PatchLibrary, &hooks);
  __android_log_print(ANDROID_LOG_WARN, "GTA4MemCensus", "driver-map hooks: %d", hooks);
  std::thread([] {
    for (;;) {
      std::this_thread::sleep_for(std::chrono::seconds(10));
      Print();
    }
  }).detach();
}
}  // namespace quest_mem_census
#endif
