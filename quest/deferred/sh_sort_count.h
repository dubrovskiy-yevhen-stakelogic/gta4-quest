// The std-only COUNT model of SH2' -- the draws of one redrawn sun-shadow atlas window sorted inside each stencil group
// by
// (core, ref, block, j) -- against the title order. Nothing here changes a draw: gta4_quest_sh_sort 1 only counts
// (quest/deferred/m30_sh_probe.inc). Host test: quest/deferred/tests/sh_sort_count_tests.cpp
// (bash quest/deferred/tests/run_sh_sort_count_tests.sh). Header-only, std only, no namespace of its own; included
// at global scope by the host test and inside rex::graphics::gta4_native by m30_sh_probe.inc.
//
// ITEMS. One per command of the atlas window in title order (the recorder's shadow window: from its first draw to
// the first draw into another target):
//   kShSortMovable   a draw of class K (nd_af_shadow_plan.h NdShClassK ok, or a PS draw: class K allows kill
//                     / alpha test): depth GEQUAL / GREATER with write, stencil KEEP
//                    (or write mask 0) on every side the cull keeps. Theorem 4.1: any permutation of such draws
//                    between two anchors leaves depth and stencil bit for bit equal;
//   kShSortFixedDraw any other draw (the cascade quads: stencil REPLACE; depth not GEQUAL / no write): a packet
//                    that never moves and nothing moves across it (the stencil group boundary);
//   kShSortFixedCmd  a non-draw command that is not neutral (clear, resolve, texture lock, temporal update,
//                    depth handoff, ...): no packet, an anchor, and it ends every merge (the live path issues an
//                    open run before any such command);
//   kShSortNeutral   a render phase marker / resource release / environment update / registration: transparent
//                    (the head issue walks over markers; the others record nothing into the atlas).
// `block` = the A-full block the live path drew the member from (kShSortOld: the old path drew it alone), `j` its
// position in that block, `core` = nd_masks.inc NdFactsCoreHash (VS, PS, declaration, strides, every fixed-function
// field but the stencil refs, primitive), `ref` = the stencil refs (front | back << 8).
//
// PACKETS (vkCmdDrawIndexed) of a sequence: an item continues the previous draw's packet when both are block
// members with equal core and ref, the same block and j = previous j + 1 (nd_af_member_plan.h NdAfLiveSegments; a
// member of another block stays its own DrawIndexed, nd_af_member_plan.h:84-87); every other draw is a packet.
// (The live path also cuts a segment at a window chunk: not modelled -- the log prints the live count next to it.)
//   pipe   pipeline binds: the bound pipeline is (core, member?) -- a member draws with its member pipeline, an
//          old-path draw with the stock one; counted where it changes (anchors do not unbind);
//   runs   member runs: a member that does not continue a member of the same core (each run = one issue: pipeline,
//          window set, push constants, stencil);
//   blk    block binds (VB + ID + IB): a member whose run starts or whose block differs from the previous member's.
// SORTED: between two anchors the movable items are reordered by (core, ref, block, j) -- the members of a core
// first, then its old-path draws (by ref, in title order: the sort is stable); inside one (core, ref, block) the j are laid out as ascending
// chains of distinct values (0 1 2 0 1, never 0 0 1 1 2: a duplicated member would cut every merge).
// IDEAL: the sorted order with every member of one (core, ref) in one block (what mode 2 could reach if the blocks
// were rebuilt in sorted order; old-path draws stay single packets): the lower bound of the live sort.
// ASSUMPTION of SORTED / IDEAL: the live merge (nd_af_member_plan.h NdAfLiveSegments:80-81)
// also needs the same window, consecutive window slots (p.q + 1 == c.q) and contiguous index ranges
// (p.ibase + p.icount == c.ibase). The slots q are handed out by the S9 prediction in TITLE order, so the sorted
// packet count is reachable only if mode 2 also re-lays the window records (q) in the sorted order -- a worker CPU
// cost of its own, not in this model. The log line says so (`assume q_relayout=1`), the report's VERDICT too.
// PER REDRAW: ShSortAcc counts redraw FRAMES (frames with >= 1 window) and windows apart: a frame with two windows
// (another square depth-only target, a window cut by a foreign draw) adds both to one redraw.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

enum : uint8_t { kShSortMovable = 0, kShSortFixedDraw = 1, kShSortFixedCmd = 2, kShSortNeutral = 3 };
constexpr uint64_t kShSortOld = 0;  // ShSortItem::block of a draw the old path drew alone

struct ShSortItem {
  uint64_t core = 0;
  uint64_t block = kShSortOld;
  uint32_t j = 0;
  uint32_t ref = 0;
  uint8_t kind = kShSortMovable;
};

struct ShSortSeq {
  uint64_t packets = 0, pipe = 0, runs = 0, blk = 0;
};

struct ShSortCounts {
  uint64_t items = 0, draws = 0, movable = 0, members = 0, fixed_draws = 0, fixed_cmds = 0, neutral = 0;
  uint64_t groups = 0;  // stretches between anchors holding >= 1 movable draw
  uint64_t moved = 0;   // movable draws whose position the sort changed
  ShSortSeq title, sorted, ideal;
};

// The counts of `order` (indices into `items`, neutral items already left out). `ideal`: members of equal core and
// ref merge whatever their block / j.
inline ShSortSeq ShSortWalk(const std::vector<ShSortItem>& items, const std::vector<uint32_t>& order, bool ideal) {
  ShSortSeq s;
  const ShSortItem* prev = nullptr;  // the previous draw (nullptr after an anchor command)
  bool have_pipe = false, pipe_member = false;
  uint64_t pipe_core = 0;
  for (uint32_t idx : order) {
    const ShSortItem& it = items[idx];
    if (it.kind == kShSortFixedCmd) {
      prev = nullptr;
      continue;
    }
    const bool member = it.block != kShSortOld;
    const bool prev_member = prev && prev->block != kShSortOld;
    const bool same_run = member && prev_member && prev->core == it.core;
    const bool merge = same_run && prev->ref == it.ref &&
                       (ideal || (prev->block == it.block && it.j == prev->j + 1));
    if (!merge) ++s.packets;
    if (member && !same_run) ++s.runs;
    if (member && (!same_run || (!ideal && prev->block != it.block))) ++s.blk;
    if (!have_pipe || pipe_core != it.core || pipe_member != member) {
      ++s.pipe;
      have_pipe = true;
      pipe_core = it.core;
      pipe_member = member;
    }
    prev = &it;
  }
  return s;
}

// The sorted order of `items` (neutral items left out): anchors in place, the movable draws between two anchors
// reordered as described above.
inline std::vector<uint32_t> ShSortOrder(const std::vector<ShSortItem>& items) {
  std::vector<uint32_t> out;
  out.reserve(items.size());
  std::vector<uint32_t> stretch, chained;
  const auto flush = [&] {
    if (stretch.empty()) return;
    std::stable_sort(stretch.begin(), stretch.end(), [&](uint32_t a, uint32_t b) {
      const ShSortItem &x = items[a], &y = items[b];
      if (x.core != y.core) return x.core < y.core;
      // members first, old-path draws last (in title order among equal keys: the sort is stable)
      const bool ox = x.block == kShSortOld, oy = y.block == kShSortOld;
      if (ox != oy) return oy;
      if (x.ref != y.ref) return x.ref < y.ref;
      if (ox) return false;
      if (x.block != y.block) return x.block < y.block;
      return x.j < y.j;
    });
    // Ascending chains of distinct j inside each (core, ref, block) of members.
    size_t i = 0;
    while (i < stretch.size()) {
      const ShSortItem& h = items[stretch[i]];
      size_t e = i + 1;
      while (e < stretch.size() && items[stretch[e]].core == h.core && items[stretch[e]].ref == h.ref &&
             items[stretch[e]].block == h.block)
        ++e;
      if (h.block == kShSortOld || e - i < 2) {
        out.insert(out.end(), stretch.begin() + i, stretch.begin() + e);
      } else {
        std::vector<uint32_t> left(stretch.begin() + i, stretch.begin() + e);  // sorted by j
        while (!left.empty()) {
          std::vector<uint32_t> rest;
          bool have = false;
          uint32_t last = 0;
          for (uint32_t idx : left) {
            if (have && items[idx].j == last) {
              rest.push_back(idx);
              continue;
            }
            out.push_back(idx);
            have = true;
            last = items[idx].j;
          }
          left.swap(rest);
        }
      }
      i = e;
    }
    stretch.clear();
  };
  for (uint32_t i = 0; i < items.size(); ++i) {
    const uint8_t k = items[i].kind;
    if (k == kShSortNeutral) continue;
    if (k == kShSortMovable) {
      stretch.push_back(i);
      continue;
    }
    flush();
    out.push_back(i);
  }
  flush();
  return out;
}

inline ShSortCounts ShSortCount(const std::vector<ShSortItem>& items) {
  ShSortCounts c;
  c.items = items.size();
  std::vector<uint32_t> title;
  title.reserve(items.size());
  bool stretch_has = false;
  for (uint32_t i = 0; i < items.size(); ++i) {
    const ShSortItem& it = items[i];
    switch (it.kind) {
      case kShSortNeutral:
        ++c.neutral;
        continue;
      case kShSortMovable:
        ++c.movable;
        ++c.draws;
        if (it.block != kShSortOld) ++c.members;
        if (!stretch_has) ++c.groups;
        stretch_has = true;
        break;
      case kShSortFixedDraw:
        ++c.fixed_draws;
        ++c.draws;
        if (it.block != kShSortOld) ++c.members;  // (cannot happen live: only class-K draws join a run)
        stretch_has = false;
        break;
      default:
        ++c.fixed_cmds;
        stretch_has = false;
        break;
    }
    title.push_back(i);
  }
  const std::vector<uint32_t> sorted = ShSortOrder(items);
  for (size_t p = 0; p < title.size() && p < sorted.size(); ++p)
    if (title[p] != sorted[p] && items[title[p]].kind == kShSortMovable) ++c.moved;
  c.title = ShSortWalk(items, title, false);
  c.sorted = ShSortWalk(items, sorted, false);
  c.ideal = ShSortWalk(items, sorted, true);
  return c;
}

// One draw of an atlas window into `items` (m30_sh_probe.inc M30ShCloseWindow): a change of depth target between two
// draws (another atlas / shadow context) is an anchor first -- nothing moves across it.
struct ShSortTarget {
  bool have = false;
  uint64_t last = 0;
};
inline void ShSortPushDraw(std::vector<ShSortItem>& items, ShSortTarget& t, uint64_t target, const ShSortItem& it) {
  if (t.have && target != t.last) {
    ShSortItem anchor;
    anchor.kind = kShSortFixedCmd;
    items.push_back(anchor);
  }
  t.have = true;
  t.last = target;
  items.push_back(it);
}

// The per-redraw sums of a log window (m30_sh_probe.inc "m30-sh count" line). `redraws` = redraw frames with >= 1
// window (the divisor of every per-redraw value), `windows` = the windows summed into them.
struct ShSortAcc {
  uint64_t redraws = 0, windows = 0;
  ShSortCounts sum;
  uint64_t live_segments = 0, live_members = 0, unmatched = 0;
  void Add(const ShSortCounts& c, uint64_t segments, uint64_t members_noted, uint64_t members_unmatched,
           bool first_in_frame = true) {
    ++windows;
    if (first_in_frame) ++redraws;
    sum.items += c.items;
    sum.draws += c.draws;
    sum.movable += c.movable;
    sum.members += c.members;
    sum.fixed_draws += c.fixed_draws;
    sum.fixed_cmds += c.fixed_cmds;
    sum.neutral += c.neutral;
    sum.groups += c.groups;
    sum.moved += c.moved;
    for (auto [d, s] : {std::pair{&sum.title, &c.title}, std::pair{&sum.sorted, &c.sorted},
                        std::pair{&sum.ideal, &c.ideal}}) {
      d->packets += s->packets;
      d->pipe += s->pipe;
      d->runs += s->runs;
      d->blk += s->blk;
    }
    live_segments += segments;
    live_members += members_noted;
    unmatched += members_unmatched;
  }
  // The packets the live path issued: its segments + every draw it did not merge (old path, quads).
  uint64_t LivePackets() const { return live_segments + (sum.draws - std::min(sum.draws, sum.members)); }
  double Per(uint64_t v) const { return redraws ? double(v) / double(redraws) : 0.0; }
  // Row 5 gate: the sort must save >= 150 packets per redraw (title model - sorted).
  double SavePerRedraw() const { return Per(sum.title.packets) - Per(sum.sorted.packets); }
  double IdealSavePerRedraw() const { return Per(sum.title.packets) - Per(sum.ideal.packets); }
};
constexpr double kShSortGatePackets = 150.0;
