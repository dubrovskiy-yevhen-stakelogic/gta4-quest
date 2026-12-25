// R7 v2 A-full, step S8 the block cache, its member index, the greedy coverage of a run by blocks,
// the frame build budget, consolidation, LRU eviction, the segments of a run, the device layout of
// a block, the GPU job tables of nd_af_block.comp and the CPU reference of what that shader
// writes. Header-only, std only, no namespace of its own (as nd_af_sim.h). It includes what it
// uses (S10: it compiles on its own): <algorithm>, <cstdint>, <cstring>, <unordered_map>,
// <utility>, <vector> and nd_af_sim.h (NdSimBlockBytes). quest/deferred/nd_af_block.inc includes
// it inside rex::graphics::gta4_native, where graphics_system.cpp already included the std headers
// (their include guards make these lines no-ops); the host tests nd_af_block_tests.cpp and
// nd_af_block_gpu.cpp include it at global scope.
//
// THE MODEL IS nd_af_sim.h's (census V3), decision for decision: NdAfPlanRun makes the same
// choices as NdSimRun (consolidation, block continuation, index lookup over the newest 16
// entries with the longest forward match, one fresh block per run within the budget, old path
// otherwise) and NdAfEndFrame evicts as NdSimEndFrame (same container, same iteration), so with
// the same members, the same configuration (kNdSimCacheBytes / kNdSimBudgetBytes) and an
// allocator that never fails, every counter and every run's packet count are equal
// (nd_af_block_tests.cpp proves it on random frame streams). On top of the simulation it keeps:
//  * per block: the member keys and, per position j, vbase_j / vcount_j (= span + 1) / ibase_j /
//    icount_j, the stride, the device layout (NdAfBlockLayout), the renderer's allocation and the
//    last submission that used it (the memory is freed only after that submission completed:
//    NdAfBlockCache::retired);
//  * per run: NdAfRunPlan, the position of every member (block, j) or the old path, and the
//    segments with their DrawIndexed arguments in VkDrawIndexedIndirectCommand order
//    (index_count, instance_count 1, first_index, vertex_offset 0, first_instance) so D3 can write
//    them as indirect arguments unchanged;
//  * window chunks: with window_cap > 0 member i of the run has slot a = i % window_cap of window
//    i / window_cap; a segment never crosses a chunk (an extra segment counted in window_splits,
//    outside the simulation's counters) and carries first_instance = a(first member) - j0 + 65536,
//    so the VS's k = id + firstInstance - 65536 is the member's window slot for every member of
//    the segment. window_cap 0: a = run position.
// Members (template, as NdSimRun): fields key, key_title, span (UINT32_MAX: no block, old path),
// count, stride, ref. A block holds <= max_members (65535: the ID stream is uint16) members of one
// stride; a block that would break either is refused like a failed allocation (old path).
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <utility>
#include <vector>

#include "nd_af_sim.h"

constexpr uint64_t kNdAfOldPath = UINT64_MAX;  // NdAfPos::block of an old-path member
constexpr uint64_t kNdAfBlockAlign = 256;      // allocation granularity of a block
constexpr uint32_t kNdAfFirstInstanceBias = 65536;

struct NdAfBlockConfig {
  uint64_t cache_bytes = 64ull << 20;   // gta4_quest_nd_block_cache_mb
  uint64_t budget_bytes = 4ull << 20;   // gta4_quest_nd_block_build_mb
  uint32_t max_members = 65535;
};

// Device layout of a block, bytes from the start of its allocation: VB, ID (uint16 per vertex),
// IB' (uint16 when vertices <= 65535, else uint32); regions 16-byte aligned, the whole 256.
struct NdAfBlockLayout {
  uint32_t vertices = 0, indices = 0, stride = 0;
  bool index32 = false;
  uint64_t vb_offset = 0, id_offset = 0, ib_offset = 0, bytes = 0;
  uint32_t vb_words = 0, id_words = 0, ib_words = 0;
};

inline uint64_t NdAfAlignUp(uint64_t value, uint64_t alignment) {
  return (value + alignment - 1) / alignment * alignment;
}

inline NdAfBlockLayout NdAfMakeLayout(uint32_t vertices, uint32_t indices, uint32_t stride) {
  NdAfBlockLayout l;
  l.vertices = vertices;
  l.indices = indices;
  l.stride = stride;
  l.index32 = vertices > 65535;
  l.vb_offset = 0;
  l.vb_words = uint32_t(uint64_t(vertices) * stride / 4);
  l.id_offset = NdAfAlignUp(uint64_t(vertices) * stride, 16);
  l.id_words = (vertices + 1) / 2;
  l.ib_offset = NdAfAlignUp(l.id_offset + uint64_t(l.id_words) * 4, 16);
  l.ib_words = l.index32 ? indices : (indices + 1) / 2;
  l.bytes = NdAfAlignUp(l.ib_offset + uint64_t(l.ib_words) * 4, kNdAfBlockAlign);
  return l;
}

// One block position's GPU source -- the mapped bytes the block dispatch copies (the vertex span at the source stride
// and the index range, in the upload ring or a persistent range), hashed when the member's sources are noted
// (NdAfBlockNoteSources) and again right before the pre-command buffer that builds the block is submitted
// (NdAfBlockSubmitList). The guest payload hash (`pay`) is a sanity field only: a buffer resource's payload is
// immutable under its (handle, generation), which the member key holds, so a key-equal member always hashes equal.
struct NdAfDiagSrc {
  uint64_t h = 0;    // the mapped source bytes at NoteSources (| 1; 0: no source / not hashed)
  uint64_t pay = 0;  // the guest payload span (NdpShSrcHash | 1; 0: none)
  const uint8_t* vb = nullptr;  // the mapped spans; valid only until the build's submit (cleared there)
  const uint8_t* ib = nullptr;
  uint32_t vb_n = 0, ib_n = 0;
  uint8_t kind = 0;   // the vertex source: 0 a persistent range, 1 upload_buffer_, 2 an overflow upload buffer
  uint8_t state = 0;  // kNdAfDiagSrc*: 0 not re-hashed yet (pending), 1 equal at the submit, 2 changed, 3 no re-hash
};
enum : uint8_t { kNdAfDiagSrcPending = 0, kNdAfDiagSrcEqual = 1, kNdAfDiagSrcChanged = 2, kNdAfDiagSrcNone = 3 };

struct NdAfBlock {
  std::vector<uint64_t> keys;
  std::vector<uint32_t> vbase, vcount, ibase, icount;
  NdAfBlockLayout layout{};
  uint64_t bytes = 0;      // nd_af_sim.h NdSimBlockBytes (cache and budget accounting)
  uint64_t last_use = 0;   // frame (LRU)
  uint64_t built_frame = 0;
  uint64_t gpu_last_use = 0;  // NdAfBlockCache::stamp of the last frame that built or used it
  uint64_t alloc = 0;         // the renderer's allocation (0: none)
  bool pending = false;       // built this frame; the pre-command buffer is not submitted yet
  bool shadow = false;        // SH3 (nd_af_shadow.inc): built by a shadow-scope run (NdAfBlockCache::sh_bytes)
  // gta4_quest_c_sh_diag only; empty otherwise: per position, the GPU source the block dispatch reads
  // (NdAfDiagSrc)
  std::vector<NdAfDiagSrc> diag_src;
};

struct NdAfPos {
  uint64_t block = 0;  // during planning 0 = fresh; kNdAfOldPath = old path
  uint32_t j = 0;
};

struct NdAfSegment {
  // VkDrawIndexedIndirectCommand order.
  uint32_t index_count = 0, instance_count = 1, first_index = 0;
  int32_t vertex_offset = 0;
  uint32_t first_instance = 0;  // a - j0 + 65536
  uint64_t block = 0;
  uint32_t j0 = 0;                          // block position of member_begin
  uint32_t member_begin = 0, member_end = 0;  // run members [begin, end)
  uint32_t window = 0, slot = 0;            // chunk of member_begin and its slot a
  uint16_t ref = 0;
};

struct NdAfRunPlan {
  std::vector<NdAfPos> pos;
  std::vector<NdAfSegment> segments;
  uint64_t new_block = 0;  // the block this run built (0: none)
  bool consolidated = false;
  uint64_t packets = 0;          // segments + old-path members (the simulation's packets)
  uint32_t window_splits = 0;    // segments added by window chunks (not in packets)
  uint32_t old_members = 0;
};

struct NdAfBlockCache {
  NdAfBlockConfig config{};
  std::unordered_map<uint64_t, NdAfBlock> blocks;
  std::unordered_map<uint64_t, std::vector<std::pair<uint64_t, uint32_t>>> index;  // key -> (block, j)
  std::unordered_map<uint64_t, std::pair<uint64_t, uint32_t>> frag;  // run -> (frame, fragmented frames)
  uint64_t next_id = 1, cache_bytes = 0, frame = 0, budget_left = 4ull << 20, frame_built = 0;
  uint64_t stamp = 0;  // the renderer's submission of the frame being planned
  // SDC SR1 step 6 (quest/sdc/sdc_memo.inc, the run items): moves whenever a block leaves the cache (eviction,
  // consolidation's victim, the reset). A (block, j) position remembered under an equal epoch still names the
  // same geometry. Never reset to an earlier value (NdAfCacheInit).
  uint64_t evict_epoch = 1;
  bool frame_short = false;
  // The simulation's counters (nd_af_sim.h NdAfSim, same meaning).
  uint64_t runs = 0, members = 0, segments = 0, extra_segments = 0, ref_segments = 0, fresh = 0,
           old_path = 0, unblockable = 0, built_bytes = 0, max_frame_built = 0, budget_frames = 0,
           consolidations = 0, evicted_bytes = 0, packets = 0;
  // Beyond the simulation.
  uint64_t window_splits = 0, alloc_failed = 0, dropped = 0, built_blocks = 0;
  uint64_t sh_bytes = 0;  // Bytes of resident blocks with `shadow` (the shadow cache cap)
  // Evicted / dropped blocks' allocations and the last stamp that used them: the renderer frees
  // each once that stamp's submission completed, then erases the entry.
  std::vector<std::pair<uint64_t, uint64_t>> retired;
};

inline void NdAfCacheInit(NdAfBlockCache& c, const NdAfBlockConfig& config) {
  const uint64_t epoch = c.evict_epoch + 1;
  c = NdAfBlockCache{};
  c.evict_epoch = epoch;
  c.config = config;
  c.budget_left = config.budget_bytes;
}

// The block of `members` (in order, all blockable): keys, member ranges, layout, bytes.
// Returns false when it breaks a block rule (stride mix, stride % 4, too many members).
template <typename Member>
bool NdAfDescribeBlock(const NdAfBlockConfig& config, const std::vector<const Member*>& members,
                       const std::vector<uint64_t>& keys, NdAfBlock& block) {
  if (members.empty() || members.size() > config.max_members) return false;
  const uint32_t stride = uint32_t(members[0]->stride);
  if (!stride || stride % 4) return false;
  block = NdAfBlock{};
  block.keys = keys;
  uint64_t vertices = 0, indices = 0;
  for (const Member* m : members) {
    if (uint32_t(m->stride) != stride) return false;
    block.vbase.push_back(uint32_t(vertices));
    block.vcount.push_back(m->span + 1);
    block.ibase.push_back(uint32_t(indices));
    block.icount.push_back(m->count);
    vertices += uint64_t(m->span) + 1;
    indices += m->count;
  }
  if (vertices >= (1ull << 24) || indices >= (1ull << 30)) return false;
  block.layout = NdAfMakeLayout(uint32_t(vertices), uint32_t(indices), stride);
  return true;
}

// One run (n >= 2) through the cache (nd_af_sim.h NdSimRun, decision for decision). `alloc(id,
// block)` gets every block the run would build (memory for block.layout.bytes; sets block.alloc)
// and returns false when it cannot: the block is not created (a consolidation falls back to
// covering, fresh members go the old path) and alloc_failed counts it.
template <typename Member, typename Alloc>
NdAfRunPlan NdAfPlanRun(NdAfBlockCache& c, const std::vector<Member>& m, uint64_t run_id,
                        bool title, uint32_t window_cap, Alloc&& alloc) {
  const size_t n = m.size();
  NdAfRunPlan plan;
  const auto key = [&](size_t i) { return title ? m[i].key_title : m[i].key; };
  const auto blockable = [&](size_t i) {
    return m[i].span != UINT32_MAX && m[i].count && m[i].stride;
  };
  ++c.runs;
  c.members += n;
  // NdSimRun's insert, after the allocation succeeded. Returns the id (0: refused).
  const auto insert = [&](const std::vector<const Member*>& members, std::vector<uint64_t> keys,
                          uint64_t bytes) -> uint64_t {
    NdAfBlock block;
    if (!NdAfDescribeBlock(c.config, members, keys, block)) {
      ++c.alloc_failed;
      return 0;
    }
    const uint64_t id = c.next_id;
    if (!alloc(id, block)) {
      ++c.alloc_failed;
      return 0;
    }
    ++c.next_id;
    for (uint32_t j = 0; j < block.keys.size(); ++j) c.index[block.keys[j]].emplace_back(id, j);
    c.cache_bytes += bytes;
    c.built_bytes += bytes;
    c.frame_built += bytes;
    c.budget_left -= std::min(c.budget_left, bytes);
    block.bytes = bytes;
    block.last_use = c.frame;
    block.built_frame = c.frame;
    block.gpu_last_use = c.stamp;
    block.pending = true;
    ++c.built_blocks;
    c.blocks.emplace(id, std::move(block));
    return id;
  };
  std::vector<NdAfPos>& pos = plan.pos;
  pos.assign(n, NdAfPos{});
  auto& frag = c.frag[run_id];
  bool all_blockable = true;
  for (size_t i = 0; i < n; ++i) all_blockable = all_blockable && blockable(i);
  std::vector<const Member*> whole;
  if (frag.second >= 2 && all_blockable)
    for (const Member& member : m) whole.push_back(&member);
  const uint64_t whole_bytes = whole.empty() ? 0 : NdSimBlockBytes(whole);
  bool consolidate = !whole.empty() && whole_bytes <= c.budget_left;
  if (consolidate) {
    std::vector<uint64_t> keys(n);
    for (size_t i = 0; i < n; ++i) keys[i] = key(i);
    const uint64_t id = insert(whole, std::move(keys), whole_bytes);
    if (id) {
      for (size_t i = 0; i < n; ++i) pos[i] = {id, uint32_t(i)};
      ++c.consolidations;
      frag.second = 0;
      plan.new_block = id;
      plan.consolidated = true;
    } else {
      consolidate = false;  // covered below
    }
  }
  if (!consolidate) {
    for (size_t i = 0; i < n; ++i) {
      if (!blockable(i)) {
        pos[i].block = kNdAfOldPath;
        ++c.unblockable;
        continue;
      }
      if (i && pos[i - 1].block && pos[i - 1].block != kNdAfOldPath) {
        const auto b = c.blocks.find(pos[i - 1].block);
        if (b != c.blocks.end() && pos[i - 1].j + 1 < b->second.keys.size() &&
            b->second.keys[pos[i - 1].j + 1] == key(i)) {
          pos[i] = {pos[i - 1].block, pos[i - 1].j + 1};
          continue;
        }
      }
      const auto found = c.index.find(key(i));
      if (found == c.index.end()) continue;  // fresh
      size_t best = 0;
      const auto& entries = found->second;
      for (size_t e = 0; e < entries.size() && e < 16; ++e) {
        const uint64_t id = entries[entries.size() - 1 - e].first;
        const uint32_t j = entries[entries.size() - 1 - e].second;
        const auto b = c.blocks.find(id);
        if (b == c.blocks.end()) continue;
        size_t t = 0;
        while (i + t < n && j + t < b->second.keys.size() && b->second.keys[j + t] == key(i + t)) ++t;
        if (t > best) {
          best = t;
          pos[i] = {id, j};
        }
      }
    }
    std::vector<const Member*> fresh;
    std::vector<size_t> fresh_at;
    for (size_t i = 0; i < n; ++i) {
      if (pos[i].block == 0) {
        fresh.push_back(&m[i]);
        fresh_at.push_back(i);
      }
    }
    if (!fresh.empty()) {
      const uint64_t bytes = NdSimBlockBytes(fresh);
      uint64_t id = 0;
      if (bytes <= c.budget_left) {
        std::vector<uint64_t> keys;
        for (size_t i : fresh_at) keys.push_back(key(i));
        id = insert(fresh, std::move(keys), bytes);
      }
      if (id) {
        for (uint32_t k = 0; k < fresh_at.size(); ++k) pos[fresh_at[k]] = {id, k};
        c.fresh += fresh.size();
        plan.new_block = id;
      } else {
        for (size_t i : fresh_at) pos[i].block = kNdAfOldPath;
        c.frame_short = true;
      }
    }
  }
  // Segments (NdSimRun's count; window chunks on top).
  uint64_t segments = 0, old = 0;
  for (size_t i = 0; i < n; ++i) {
    if (pos[i].block == kNdAfOldPath) {
      ++old;
      continue;
    }
    auto b = c.blocks.find(pos[i].block);
    if (b != c.blocks.end()) {
      b->second.last_use = c.frame;
      b->second.gpu_last_use = std::max(b->second.gpu_last_use, c.stamp);
    }
    const bool contiguous = i && pos[i - 1].block == pos[i].block && pos[i - 1].j + 1 == pos[i].j;
    const bool same_ref = contiguous && m[i - 1].ref == m[i].ref;
    const bool chunk_start = window_cap && i % window_cap == 0;
    const uint32_t j = pos[i].j;
    if (same_ref && !chunk_start) {
      NdAfSegment& s = plan.segments.back();
      s.index_count += b->second.icount[j];
      s.member_end = uint32_t(i + 1);
      continue;
    }
    if (same_ref) {
      ++plan.window_splits;  // only the window chunk ends the segment
    } else {
      ++segments;
      c.ref_segments += contiguous ? 1 : 0;  // only the stencil reference changed
    }
    NdAfSegment s;
    s.block = pos[i].block;
    s.j0 = j;
    s.first_index = b->second.ibase[j];
    s.index_count = b->second.icount[j];
    s.member_begin = uint32_t(i);
    s.member_end = uint32_t(i + 1);
    s.window = window_cap ? uint32_t(i / window_cap) : 0;
    s.slot = window_cap ? uint32_t(i % window_cap) : uint32_t(i);
    s.first_instance = s.slot + kNdAfFirstInstanceBias - j;
    s.ref = uint16_t(m[i].ref);
    plan.segments.push_back(s);
  }
  c.old_path += old;
  c.segments += segments;
  c.extra_segments += segments ? segments - 1 : 0;
  c.packets += segments + old;
  c.window_splits += plan.window_splits;
  if (!consolidate) {
    if (segments > 1 + n / 8) frag.second = frag.first + 1 == c.frame ? frag.second + 1 : 1;
    else frag.second = 0;
  }
  frag.first = c.frame;
  plan.packets = segments + old;
  plan.old_members = uint32_t(old);
  return plan;
}

// Removes block `id` from the cache and the index; its allocation goes to `retired`.
inline void NdAfRemoveBlock(NdAfBlockCache& c, std::unordered_map<uint64_t, NdAfBlock>::iterator victim) {
  const uint64_t id = victim->first;
  for (const uint64_t key : victim->second.keys) {
    auto entry = c.index.find(key);
    if (entry == c.index.end()) continue;
    auto& list = entry->second;
    list.erase(std::remove_if(list.begin(), list.end(),
                              [id](const std::pair<uint64_t, uint32_t>& p) { return p.first == id; }),
               list.end());
    if (list.empty()) c.index.erase(entry);
  }
  c.cache_bytes -= victim->second.bytes;
  if (victim->second.shadow) c.sh_bytes -= c.sh_bytes < victim->second.bytes ? c.sh_bytes : victim->second.bytes;
  if (victim->second.alloc) c.retired.emplace_back(victim->second.alloc, victim->second.gpu_last_use);
  c.blocks.erase(victim);
  ++c.evict_epoch;
}

// Frame end (nd_af_sim.h NdSimEndFrame): LRU eviction past the cache (blocks used this frame
// stay), the next budget.
inline void NdAfEndFrame(NdAfBlockCache& c) {
  while (c.cache_bytes > c.config.cache_bytes) {
    auto victim = c.blocks.end();
    for (auto it = c.blocks.begin(); it != c.blocks.end(); ++it)
      if (it->second.last_use < c.frame &&
          (victim == c.blocks.end() || it->second.last_use < victim->second.last_use))
        victim = it;
    if (victim == c.blocks.end()) break;
    c.evicted_bytes += victim->second.bytes;
    NdAfRemoveBlock(c, victim);
  }
  c.max_frame_built = std::max(c.max_frame_built, c.frame_built);
  c.budget_frames += c.frame_short ? 1 : 0;
  c.frame_short = false;
  c.frame_built = 0;
  c.budget_left = c.config.budget_bytes;
  ++c.frame;
  if (c.frag.size() > 100000) c.frag.clear();
}

// The pre-command buffer that builds this frame's blocks was submitted: they are ready.
inline void NdAfMarkSubmitted(NdAfBlockCache& c) {
  for (auto& [id, block] : c.blocks) block.pending = false;
}

// Right before the pre-command buffer that builds this frame's blocks is submitted (NdAfBlockSubmitList, before its
// copies), each pending block position's GPU source is re-hashed with `hash` (nd_af_block.inc NdAfDiagSrcHash: the
// mapped bytes the dispatch copies) and compared with its NoteSources hash; the spans are cleared (an upload ring's
// mapping is only this frame's). A position without a source or mapping: none. Blocks already submitted keep their
// state. Host test: nd_af_block_tests DiagRehash.
template <class Hash>
inline void NdAfDiagRehash(NdAfBlockCache& c, Hash&& hash) {
  for (auto& [id, block] : c.blocks) {
    if (!block.pending || block.diag_src.empty()) continue;
    for (NdAfDiagSrc& d : block.diag_src) {
      if (d.state != kNdAfDiagSrcPending) continue;
      d.state = !d.h || !d.vb || !d.ib ? kNdAfDiagSrcNone
                : hash(d) == d.h          ? kNdAfDiagSrcEqual
                                          : kNdAfDiagSrcChanged;
      d.vb = d.ib = nullptr;
    }
  }
}

// The frame's pre-command buffer was never submitted: its blocks do not exist on the GPU.
inline uint32_t NdAfDropPending(NdAfBlockCache& c) {
  uint32_t dropped = 0;
  for (auto it = c.blocks.begin(); it != c.blocks.end();) {
    if (!it->second.pending) {
      ++it;
      continue;
    }
    auto next = std::next(it);
    NdAfRemoveBlock(c, it);
    it = next;
    ++dropped;
  }
  c.dropped += dropped;
  return dropped;
}

// Every block leaves (nd_runs back to 0): all allocations to `retired`.
inline void NdAfRetireAll(NdAfBlockCache& c) {
  for (auto& [id, block] : c.blocks)
    if (block.alloc) c.retired.emplace_back(block.alloc, block.gpu_last_use);
  c.blocks.clear();
  c.index.clear();
  ++c.evict_epoch;
  c.frag.clear();
  c.cache_bytes = 0;
  c.sh_bytes = 0;
}

// ---- nd_af_block.comp tables (std430, see the shader) ----
struct NdAfGpuBlock {
  uint32_t dst_vb[2], dst_id[2], dst_ib[2];
  uint32_t job_first, job_count;
  uint32_t vb_words, id_words, ib_words;
  uint32_t word_base;
  uint32_t stride_words;
  uint32_t flags;  // bit 0: IB' uint32
  uint32_t vertices, indices;
};
static_assert(sizeof(NdAfGpuBlock) == 64, "nd_af_block.comp NdBlk");
struct NdAfGpuJob {
  uint32_t src_vb[2], src_ib[2];
  uint32_t vbase, vcount, ibase, icount;
  uint32_t min_index, j;
  uint32_t src_stride_words;  // Source vertex stride in words (0 = the block's stride_words: whole vertices)
  uint32_t pad1;
};
static_assert(sizeof(NdAfGpuJob) == 48, "nd_af_block.comp NdJob");

// Source addresses of one member (GPU) or pointers (CPU reference).
struct NdAfSrcAddr {
  uint64_t vb = 0;  // first byte of vertex min (base_vertex + min) of the member's stream
  uint64_t ib = 0;  // first byte of the member's first uint16 index (2-byte aligned)
  uint32_t min_index = 0;
  // SH3 (nd_af_shadow_plan.h NdShSpanOf): a compact member copies `block stride` bytes of each vertex from a
  // source of this stride (in words; `vb` then points at byte `off` of vertex min); 0 = whole vertices.
  uint32_t src_stride_words = 0;
};

inline void NdAfSplit(uint64_t address, uint32_t out[2]) {
  out[0] = uint32_t(address);
  out[1] = uint32_t(address >> 32);
}

// Appends block `b` (allocation at device address `base`, member sources `src` by position) to
// the dispatch tables; `total_words` is the running word count (the block's word_base).
inline void NdAfAppendGpu(const NdAfBlock& b, uint64_t base, const std::vector<NdAfSrcAddr>& src,
                          std::vector<NdAfGpuBlock>& blocks, std::vector<NdAfGpuJob>& jobs,
                          uint64_t& total_words) {
  const NdAfBlockLayout& l = b.layout;
  NdAfGpuBlock g{};
  NdAfSplit(base + l.vb_offset, g.dst_vb);
  NdAfSplit(base + l.id_offset, g.dst_id);
  NdAfSplit(base + l.ib_offset, g.dst_ib);
  g.job_first = uint32_t(jobs.size());
  g.job_count = uint32_t(b.keys.size());
  g.vb_words = l.vb_words;
  g.id_words = l.id_words;
  g.ib_words = l.ib_words;
  g.word_base = uint32_t(total_words);
  g.stride_words = l.stride / 4;
  g.flags = l.index32 ? 1u : 0u;
  g.vertices = l.vertices;
  g.indices = l.indices;
  blocks.push_back(g);
  for (uint32_t j = 0; j < b.keys.size(); ++j) {
    NdAfGpuJob job{};
    NdAfSplit(src[j].vb, job.src_vb);
    NdAfSplit(src[j].ib, job.src_ib);
    job.vbase = b.vbase[j];
    job.vcount = b.vcount[j];
    job.ibase = b.ibase[j];
    job.icount = b.icount[j];
    job.min_index = src[j].min_index;
    job.j = j;
    job.src_stride_words = src[j].src_stride_words;  // SH3 (0: whole vertices)
    jobs.push_back(job);
  }
  total_words += uint64_t(l.vb_words) + l.id_words + l.ib_words;
}

// The CPU reference of nd_af_block.comp for one block: `vb[j]` points at member j's first vertex
// byte (vertex min_j), `ib[j]` at its icount_j host uint16 indices, `min_index[j]` = min_j.
// `out` gets layout.bytes bytes (padding zero).
inline void NdAfBuildRef(const NdAfBlock& b, const std::vector<const uint8_t*>& vb,
                         const std::vector<const uint16_t*>& ib,
                         const std::vector<uint32_t>& min_index, std::vector<uint8_t>& out) {
  const NdAfBlockLayout& l = b.layout;
  out.assign(size_t(l.bytes), 0);
  for (uint32_t j = 0; j < b.keys.size(); ++j) {
    std::memcpy(out.data() + l.vb_offset + uint64_t(b.vbase[j]) * l.stride, vb[j],
                size_t(uint64_t(b.vcount[j]) * l.stride));
    for (uint32_t v = 0; v < b.vcount[j]; ++v) {
      const uint16_t id = uint16_t(j);
      std::memcpy(out.data() + l.id_offset + (uint64_t(b.vbase[j]) + v) * 2, &id, 2);
    }
    for (uint32_t t = 0; t < b.icount[j]; ++t) {
      const uint32_t value = b.vbase[j] + (uint32_t(ib[j][t]) - min_index[j]);
      const uint64_t at = uint64_t(b.ibase[j]) + t;
      if (l.index32) {
        std::memcpy(out.data() + l.ib_offset + at * 4, &value, 4);
      } else {
        const uint16_t half = uint16_t(value);
        std::memcpy(out.data() + l.ib_offset + at * 2, &half, 2);
      }
    }
  }
}

// The CPU reference of nd_af_block.comp with compact members: member j's `src_stride_words[j]` != 0 copies the
// block's stride (the attribute hull) of every source vertex of that stride (`vb[j]` at the first kept byte of
// vertex min_j), as the shader's src_stride; 0 = whole vertices (NdAfBuildRef).
inline void NdAfBuildRefCompact(const NdAfBlock& b, const std::vector<const uint8_t*>& vb,
                                const std::vector<const uint16_t*>& ib, const std::vector<uint32_t>& min_index,
                                const std::vector<uint32_t>& src_stride_words, std::vector<uint8_t>& out) {
  NdAfBuildRef(b, vb, ib, min_index, out);  // (IDs, IB' and whole-vertex members as before)
  const NdAfBlockLayout& l = b.layout;
  for (uint32_t j = 0; j < b.keys.size(); ++j) {
    if (j >= src_stride_words.size() || !src_stride_words[j]) continue;
    const uint64_t src_stride = uint64_t(src_stride_words[j]) * 4;
    for (uint32_t v = 0; v < b.vcount[j]; ++v)
      std::memcpy(out.data() + l.vb_offset + (uint64_t(b.vbase[j]) + v) * l.stride, vb[j] + v * src_stride,
                  size_t(l.stride));
  }
}

// The byte ranges NdAfBuildRef / the shader write (padding between regions is not written by
// the shader): VB, ID (whole words), IB' (whole words).
inline bool NdAfWrittenByte(const NdAfBlockLayout& l, uint64_t at) {
  return at < uint64_t(l.vb_words) * 4 ||
         (at >= l.id_offset && at < l.id_offset + uint64_t(l.id_words) * 4) ||
         (at >= l.ib_offset && at < l.ib_offset + uint64_t(l.ib_words) * 4);
}
