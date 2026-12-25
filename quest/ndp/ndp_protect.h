// Track C C-1 T1 (as built): the TEXTURE part of the render worker's retain_assembled protection, factored so the
// expansions (retain_assembled, graphics_system.cpp) and the textured native draws (NdpProtectTexset,
// quest/ndp/ndp.inc) run the same code. Std-only templates on the resource reference type (ResourceRef / shared_ptr /
// raw pointer; a resource has generation, a mutable assembly_protection_epoch and packed_depth_source): included at
// global scope by graphics_system.cpp (after ndp_live.h) and by the host test quest/ndp/tests/ndp_tests.cpp.
#pragma once

#include <cstddef>
#include <cstdint>

namespace quest_ndp {

// The stamped branch (gta4_native_stamped_protection): a resource whose stamp is not this assembly epoch is stamped
// and its generation (and its packed depth source's) appended to `fresh`; the caller inserts them under
// worker_protection_mutex_ (retain_assembled's `add`, moved here unchanged).
template <class Ref>
void StampedProtectAdd(const Ref& resource, uint32_t epoch, uint64_t* fresh, size_t& fresh_count) {
  if (!resource || resource->assembly_protection_epoch == epoch) return;
  resource->assembly_protection_epoch = epoch;
  if (resource->generation) fresh[fresh_count++] = resource->generation;
  if (resource->packed_depth_source && resource->packed_depth_source->generation)
    fresh[fresh_count++] = resource->packed_depth_source->generation;
}
template <class It>
void ProtectAssemblyTextureRefs(It begin, It end, uint32_t epoch, uint64_t* fresh, size_t& fresh_count) {
  for (It it = begin; it != end; ++it) StampedProtectAdd(*it, epoch, fresh, fresh_count);
}
// The unstamped branch's texture part (AddProtectedTextureGenerations -> VisitNativeCommandTextureGenerations: every
// non-zero generation and its packed depth source's), into any set with insert().
template <class It, class Set>
void ProtectAllTextureRefs(It begin, It end, Set& generations) {
  for (It it = begin; it != end; ++it) {
    const auto& resource = *it;
    if (!resource) continue;
    if (resource->generation) generations.insert(resource->generation);
    if (resource->packed_depth_source && resource->packed_depth_source->generation)
      generations.insert(resource->packed_depth_source->generation);
  }
}

}  // namespace quest_ndp
