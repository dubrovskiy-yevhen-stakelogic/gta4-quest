// R7 v2 A-full census V3: the record window capacity and the block-cache coverage simulation
// the census runs over the afull_x runs. Header-only, no namespace of its own; it includes the
// std headers it uses (S10: compiles on its own). nd_census.inc includes it inside
// rex::graphics::gta4_native, where graphics_system.cpp already included them (the include
// guards make the lines no-ops); quest/deferred/tests/nd_af_sim_tests.cpp at global scope. CPU
// only.
//
// Model:
//  * a block is an immutable sequence of member keys; blocks live in an LRU cache of
//    kNdSimCacheBytes (gta4_quest_nd_block_cache_mb 64); an index maps a member key to its
//    (block, position) entries;
//  * a run (n >= 2 members) is covered greedily: continue the current block when the next
//    member is its next key, else the index entry with the longest forward match, else the
//    member is fresh;
//  * the fresh members of a run, in run order, form ONE new block of this frame when its bytes
//    fit the frame's build budget (kNdSimBudgetBytes, gta4_quest_nd_block_build_mb 4); else
//    they are drawn by the old path (one packet each, a segment boundary);
//  * a member with an unknown index span (or no count / stride) cannot be copied: old path;
//  * a segment = consecutive positions of one block with one stencil reference (a reference
//    change inside a block is a new DrawIndexed, ref_segments);
//  * consolidation: a run that needed > 1 + n/8 segments in two consecutive frames gets one
//    block of all its members on its next frame (within the budget);
//  * block bytes: VB (span + 1) * stride + ID stream 2 B per vertex + IB (uint16 when the
//    block has <= 65535 vertices, else uint32).
// Member (template): fields key, key_title (the key without the IB source), span (UINT32_MAX
// unknown), count, stride, ref.
#pragma once

#include <algorithm>
#include <cstdint>
#include <unordered_map>
#include <utility>
#include <vector>

constexpr uint64_t kNdSimCacheBytes = 64ull << 20, kNdSimBudgetBytes = 4ull << 20;
// (Names apart from nd_spirv_member.h kNdAfWindowBytes: both land in rex::graphics::gta4_native.)
constexpr uint32_t kNdSimWindowBytes = 65536, kNdSimWindowHead = 4112;

// Members of a 64 KiB record window (VS prefix 4096 B + header 16 B, then R
// registers of 16 B per member; the last slot must end inside the window).
constexpr uint32_t NdAfWindowCap(uint32_t regs) {
  return regs ? (kNdSimWindowBytes - kNdSimWindowHead) / (16u * regs) : 0;
}

struct NdAfSimBlock {
  std::vector<uint64_t> keys;
  uint64_t bytes = 0, last_use = 0;
};

struct NdAfSim {
  std::unordered_map<uint64_t, NdAfSimBlock> blocks;
  std::unordered_map<uint64_t, std::vector<std::pair<uint64_t, uint32_t>>> index;  // key -> (block, j)
  std::unordered_map<uint64_t, std::pair<uint64_t, uint32_t>> frag;  // run -> (frame, fragmented frames)
  uint64_t next_id = 1, cache_bytes = 0, frame = 0, budget_left = kNdSimBudgetBytes, frame_built = 0;
  bool frame_short = false;  // a run's fresh members did not fit the budget this frame
  uint64_t runs = 0, members = 0, segments = 0, extra_segments = 0, ref_segments = 0, fresh = 0,
           old_path = 0, unblockable = 0, built_bytes = 0, max_frame_built = 0, budget_frames = 0,
           consolidations = 0, evicted_bytes = 0, packets = 0;
};

template <typename Member>
uint64_t NdSimBlockBytes(const std::vector<const Member*>& members) {
  uint64_t vertices = 0, vb = 0, indices = 0;
  for (const Member* m : members) {
    vertices += uint64_t(m->span) + 1;
    vb += (uint64_t(m->span) + 1) * (uint64_t(m->stride) + 2);
    indices += m->count;
  }
  return vb + indices * (vertices <= 65535 ? 2 : 4);
}

// One run (n >= 2) through the cache; `run_id` identifies the run across frames (core + first
// member key); `title`: member keys without the IB source. Returns the run's packets
// (segments + old-path members).
template <typename Member>
uint64_t NdSimRun(NdAfSim& sim, const std::vector<Member>& m, uint64_t run_id, bool title) {
  const size_t n = m.size();
  const auto key = [&](size_t i) { return title ? m[i].key_title : m[i].key; };
  const auto blockable = [&](size_t i) {
    return m[i].span != UINT32_MAX && m[i].count && m[i].stride;
  };
  ++sim.runs;
  sim.members += n;
  const auto insert = [&sim](std::vector<uint64_t> keys, uint64_t bytes) {
    const uint64_t id = sim.next_id++;
    for (uint32_t j = 0; j < keys.size(); ++j) sim.index[keys[j]].emplace_back(id, j);
    sim.cache_bytes += bytes;
    sim.built_bytes += bytes;
    sim.frame_built += bytes;
    sim.budget_left -= std::min(sim.budget_left, bytes);
    NdAfSimBlock block;
    block.keys = std::move(keys);
    block.bytes = bytes;
    block.last_use = sim.frame;
    sim.blocks.emplace(id, std::move(block));
    return id;
  };
  struct Pos {
    uint64_t block = 0;  // 0: fresh, UINT64_MAX: old path
    uint32_t j = 0;
  };
  std::vector<Pos> pos(n);
  auto& frag = sim.frag[run_id];
  bool all_blockable = true;
  for (size_t i = 0; i < n; ++i) all_blockable = all_blockable && blockable(i);
  std::vector<const Member*> whole;
  if (frag.second >= 2 && all_blockable)
    for (const Member& member : m) whole.push_back(&member);
  const uint64_t whole_bytes = whole.empty() ? 0 : NdSimBlockBytes(whole);
  const bool consolidate = !whole.empty() && whole_bytes <= sim.budget_left;
  if (consolidate) {
    std::vector<uint64_t> keys(n);
    for (size_t i = 0; i < n; ++i) keys[i] = key(i);
    const uint64_t id = insert(std::move(keys), whole_bytes);
    for (size_t i = 0; i < n; ++i) pos[i] = {id, uint32_t(i)};
    ++sim.consolidations;
    frag.second = 0;
  } else {
    for (size_t i = 0; i < n; ++i) {
      if (!blockable(i)) {
        pos[i].block = UINT64_MAX;
        ++sim.unblockable;
        continue;
      }
      if (i && pos[i - 1].block && pos[i - 1].block != UINT64_MAX) {
        const auto b = sim.blocks.find(pos[i - 1].block);
        if (b != sim.blocks.end() && pos[i - 1].j + 1 < b->second.keys.size() &&
            b->second.keys[pos[i - 1].j + 1] == key(i)) {
          pos[i] = {pos[i - 1].block, pos[i - 1].j + 1};
          continue;
        }
      }
      const auto found = sim.index.find(key(i));
      if (found == sim.index.end()) continue;  // fresh
      // The newest entries first (a consolidated block is appended last; scanning the oldest 8
      // would never find it once a key has 8 older entries and re-consolidate every 2 frames).
      size_t best = 0;
      const auto& entries = found->second;
      for (size_t c = 0; c < entries.size() && c < 16; ++c) {
        const uint64_t id = entries[entries.size() - 1 - c].first;
        const uint32_t j = entries[entries.size() - 1 - c].second;
        const auto b = sim.blocks.find(id);
        if (b == sim.blocks.end()) continue;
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
      if (bytes <= sim.budget_left) {
        std::vector<uint64_t> keys;
        for (size_t i : fresh_at) keys.push_back(key(i));
        const uint64_t id = insert(std::move(keys), bytes);
        for (uint32_t k = 0; k < fresh_at.size(); ++k) pos[fresh_at[k]] = {id, k};
        sim.fresh += fresh.size();
      } else {
        for (size_t i : fresh_at) pos[i].block = UINT64_MAX;
        sim.frame_short = true;
      }
    }
  }
  uint64_t segments = 0, old = 0;
  for (size_t i = 0; i < n; ++i) {
    if (pos[i].block == UINT64_MAX) {
      ++old;
      continue;
    }
    if (auto b = sim.blocks.find(pos[i].block); b != sim.blocks.end()) b->second.last_use = sim.frame;
    const bool contiguous = i && pos[i - 1].block == pos[i].block && pos[i - 1].j + 1 == pos[i].j;
    if (contiguous && m[i - 1].ref == m[i].ref) continue;
    ++segments;
    sim.ref_segments += contiguous ? 1 : 0;  // only the stencil reference changed
  }
  sim.old_path += old;
  sim.segments += segments;
  sim.extra_segments += segments ? segments - 1 : 0;
  sim.packets += segments + old;
  if (!consolidate) {
    if (segments > 1 + n / 8) frag.second = frag.first + 1 == sim.frame ? frag.second + 1 : 1;
    else frag.second = 0;
  }
  frag.first = sim.frame;
  return segments + old;
}

// a8f (gta4_quest_af_consolidate; nd_af_head.h "head-issue consolidation"): the next plan of run `run_id` consolidates
// -- its fragmented-frames count is raised to 2, the threshold NdSimRun and NdAfPlanRun test (one block of the whole
// run when every member is blockable and it fits the frame budget; otherwise the run is covered as usual and the count
// follows its own segments again). `frag`: NdAfSim::frag or NdAfBlockCache::frag (one type). The renderer calls it on
// both maps for the same run (the simulation while it is valid), so the two keep making the same decisions
// (nd_af_block_tests.cpp RandomStreams with forcing).
template <typename FragMap>
void NdAfForceConsolidate(FragMap& frag, uint64_t run_id) {
  auto& f = frag[run_id];
  if (f.second < 2) f.second = 2;
}

// Frame end: LRU eviction past the cache (blocks used this frame stay), the next budget.
inline void NdSimEndFrame(NdAfSim& sim) {
  while (sim.cache_bytes > kNdSimCacheBytes) {
    auto victim = sim.blocks.end();
    for (auto it = sim.blocks.begin(); it != sim.blocks.end(); ++it)
      if (it->second.last_use < sim.frame &&
          (victim == sim.blocks.end() || it->second.last_use < victim->second.last_use))
        victim = it;
    if (victim == sim.blocks.end()) break;
    const uint64_t id = victim->first;
    for (const uint64_t key : victim->second.keys) {
      auto entry = sim.index.find(key);
      if (entry == sim.index.end()) continue;
      auto& list = entry->second;
      list.erase(std::remove_if(list.begin(), list.end(),
                                [id](const std::pair<uint64_t, uint32_t>& p) { return p.first == id; }),
                 list.end());
      if (list.empty()) sim.index.erase(entry);
    }
    sim.cache_bytes -= victim->second.bytes;
    sim.evicted_bytes += victim->second.bytes;
    sim.blocks.erase(victim);
  }
  sim.max_frame_built = std::max(sim.max_frame_built, sim.frame_built);
  sim.budget_frames += sim.frame_short ? 1 : 0;
  sim.frame_short = false;
  sim.frame_built = 0;
  sim.budget_left = kNdSimBudgetBytes;
  ++sim.frame;
  if (sim.frag.size() > 100000) sim.frag.clear();
}
