// The FAST reader of the RAGE static draw path. std only; needs rage_static.h.
//
// WHY. BuildDrawList costs 2.5 ms a frame on the route (Quest 3, 858 commands): 68 % of it is loads of the game's
// cold structures - model, geometry, shader, effect, buffers - the same structures for the same drawable frame after
// frame. A native path that reads them all again is no cheaper than the guest routine it replaces.
//
// WHAT. Per drawable (and draw mode, buffer index, path) the reader's own functions run ONCE over every model and
// geometry, without culling, into a prototype list; every load of a word that may change while the drawable stays
// (Loader::V32: texture / buffer / declaration / shader-object pointers, the instance's value pointers) is recorded
// as {address, value}. Per command then:
//   1. BuildHead, unchanged: the command, the drawable, the prologue values, the matrices, the frustum;
//   2. the entry's identity (drawable, shader group, model list) is compared; every `full_period` frames all of
//      the entry's recorded words are read again; a different word rebuilds the entry (the full functions again);
//   3. the walk of sub_828C4338 / sub_828CC1A0 runs over the cached bounds, buckets and sort keys and yields the
//      prototype's draws in the game's order; for every geometry it draws, the MATERIAL's recorded words (the
//      instance's value pointers, the texture objects' pointers: Loader::H32) are read again right there.
// (Reading every word at every command is exact but dearer than the full reader, and a recorded word moves very
// rarely. Hence the split: what a living drawable can change is its material's pointers; the rest is the structure
// of a loaded resource and is only guarded in rotation. Whether the split misses anything is what FastEqual
// measures.)
// The register VALUES are not part of the result: the prototype's blob is as old as the entry. A consumer reads the
// values from RegWrite::source when it needs them.
//
// EXACTNESS is not argued here, it is measured: FastEqual compares the fast result with BuildDrawList's for the same
// command, field by field (the shadow does it for every command of a lap before anything relies on this file).
// Anything the cache does not expect - a failed read, a refusal of the full functions, too large - marks the entry
// refused and the command falls back to BuildDrawList.
#pragma once

#include <cstdint>
#include <cstring>
#include <memory>
#include <unordered_map>
#include <vector>

#include "rage_static.h"

#if defined(__GNUC__) || defined(__clang__)
#define QUEST_RAGE_PREFETCH(p) __builtin_prefetch(p)
#else
#define QUEST_RAGE_PREFETCH(p) ((void)(p))
#endif

namespace quest_rage {

struct FastGeometry {
  uint32_t first[2] = {0, 0};  // the prototype draws for end = 0 / 1 (the depth-only path: [0] only)
  uint32_t hot_first[2] = {0, 0}, hot_words[2] = {0, 0};  // FastEntry::hot spans of the two variants ({address, value})
  uint16_t count = 0;          // draws per variant (0: no technique in this draw mode)
  uint16_t sort_key = 0;
  uint8_t bucket = 0;
};
struct FastModel {
  uint32_t model = 0;       // 0: a null entry of the list (skipped by the walk)
  uint32_t first_geometry = 0, geometry_count = 0;
  uint32_t first_sphere = 0;  // FastEntry::spheres index (x4 floats); valid when has_bounds
  bool has_bounds = false;
};
struct FastEntry {
  // key
  uint32_t drawable = 0, draw_mode = 0, buffer_index = 0;
  Path path = Path::kMaterial;
  // identity, read again per command
  uint32_t shader_group = 0, lod_list = 0, models = 0, model_count = 0;
  bool refused = false;
  std::vector<FastModel> model;
  std::vector<FastGeometry> geometry;
  std::vector<float> spheres;
  DrawList proto;
  std::vector<uint32_t> vol;   // {address, value} pairs: read again in rotation
  std::vector<uint32_t> hot;   // {address, value} pairs of the materials, per geometry and variant: read per draw
  uint32_t checked_frame = 0;  // the frame of the last full read
  std::vector<uint64_t> user;  // per prototype draw, zeroed at every (re)build: the consumer's (a cached signature)
  uint32_t builds = 0;
};

struct FastCounters {
  uint64_t commands = 0, fast = 0, fallback = 0;  // fallback: the entry is refused, BuildDrawList decides
  uint64_t built = 0, rebuilt_identity = 0, rebuilt_volatile = 0, cleared = 0;
  uint64_t rebuilt_hot = 0;                       // a material's word moved (seen at the draw)
  uint64_t vol_words = 0;                         // recorded words read again (rotation + materials)
  uint64_t full_checks = 0;                       // entries whose every word was read again
  uint64_t slot_hits = 0;                         // the slot was found by the command's own key
};

// One slot of the cache's table: everything a command needs to START - found by the command's own bytes (model
// index, path) and three globals, before a single structure of the game is read. It holds the addresses the command
// is about to read, so they are fetched all at once while the matrices are computed (profile: the reader's time is
// cache misses on a dependent chain - table bucket, entry, model info, holder, drawable, model list, the material's
// words - about 18 lines a command one after another).
struct alignas(64) FastSlot {
  uint32_t draw_mode = 0;
  uint16_t model_index = 0;
  uint8_t path = 0, buffer_index = 0;
  uint8_t used = 0, refused = 0, pad[2] = {};
  // identity of the entry (as in FastEntry)
  uint32_t drawable = 0, shader_group = 0, lod_list = 0, models = 0, model_count = 0;
  uint32_t checked_frame = 0;  // the frame of the entry's last full read
  FastEntry* entry = nullptr;
  // The entry's arrays (FastModel, FastGeometry, spheres, material words): the walk reads them through these, so
  // a command touches no line of the FastEntry itself.
  const void* own[4] = {};
  uint32_t guest[12] = {};  // guest addresses read by the head and the walk (0 = none)
};
static_assert(sizeof(FastSlot) == 128);

struct FastCache {
  std::vector<FastSlot> slots = std::vector<FastSlot>(size_t{1} << 15);
  std::vector<std::unique_ptr<FastEntry>> entries;
  FastCounters c;
  uint32_t max_entries = 24000;  // (3/4 of the table)
  void Clear() {
    for (FastSlot& slot : slots) slot = FastSlot{};
    entries.clear();
    ++c.cleared;
  }
  uint32_t frame = 0;         // the caller's frame serial
  uint32_t full_period = 64;  // frames between two full reads of an entry (0: at every command)
};

// The result of one command. `head` holds the command-level fields of a DrawList (status, empty, path, command,
// drawable, c0_11, ambient, light, ...); its vectors are unused. `draws` index `entry->proto.draws`.
struct FastOut {
  DrawList head;
  const FastEntry* entry = nullptr;
  FastEntry* entry_mut = nullptr;  // (for `user`)
  std::vector<uint32_t> draws;
  bool fallback = false;  // nothing above is valid: use BuildDrawList
};

namespace detail {

template <class M>
void FastBuildEntry(const M& mem, const DrawList& head, uint32_t buffer_index, FastEntry* e) {
  const uint32_t builds = e->builds + 1;
  *e = FastEntry{};
  e->builds = builds;
  e->drawable = head.drawable, e->draw_mode = head.draw_mode, e->buffer_index = buffer_index, e->path = head.path;
  e->shader_group = head.shader_group, e->lod_list = head.lod_list;
  Loader<M> l{mem};
  l.vol = &e->vol;
  e->proto.Clear();
  e->proto.path = head.path, e->proto.draw_mode = head.draw_mode, e->proto.shader_group = head.shader_group;
  Ctx<M> c{l, e->proto, {}, {}, {}};
  c.buffer_index = buffer_index;
  const auto refuse = [e] { e->refused = true; };
  e->model_count = l.U16(head.lod_list + off::kListCount);
  if (l.bad || e->model_count > kMaxModels) return refuse();
  e->models = e->model_count ? l.Ptr(head.lod_list + off::kListModels) : 0;
  if (l.bad) return refuse();
  const uint32_t shaders = l.Ptr(head.shader_group + off::kGroupShaders);
  if (l.bad) return refuse();
  e->model.resize(e->model_count);
  for (uint32_t m = 0; m < e->model_count; ++m) {
    FastModel& fm = e->model[m];
    // (the path with materials skips a null model; the depth-only path dereferences it: refused here)
    fm.model = head.path == Path::kMaterial ? l.V32(e->models + 4 * m) : l.VPtr(e->models + 4 * m);
    if (l.bad) return refuse();
    if (!fm.model) continue;
    const uint32_t count = l.U16(fm.model + off::kModelGeometryCount);
    if (count > kMaxGeometries) return refuse();
    fm.first_geometry = uint32_t(e->geometry.size()), fm.geometry_count = count;
    if (head.path == Path::kMaterial) {
      const uint32_t bounds = l.V32(fm.model + off::kModelBounds);
      if (bounds) {
        // sub_828C4338 reads the whole sphere at `bounds`; unless the model has exactly one geometry, the sphere at
        // bounds + 16 and then one per geometry but the last at bounds + 32 + 16 * i: count + 1 spheres (2 for an
        // empty model, whose second sphere the routine reads as well)
        const uint32_t spheres = count == 1 ? 1 : (count + 1 < 2 ? 2 : count + 1);
        fm.has_bounds = true, fm.first_sphere = uint32_t(e->spheres.size() / 4);
        for (uint32_t s = 0; s < spheres * 4; ++s) e->spheres.push_back(l.F32(bounds + 4 * s));
      }
    }
    if (!count) continue;
    const uint32_t map = l.VPtr(fm.model + off::kModelShaderMap);
    if (l.bad) return refuse();
    e->geometry.resize(e->geometry.size() + count);
    for (uint32_t i = 0; i < count; ++i) {
      FastGeometry& g = e->geometry[fm.first_geometry + i];
      const uint32_t shader = l.VPtr(shaders + 4 * l.U16(map + 2 * i));
      if (l.bad) return refuse();
      g.bucket = l.U8(shader + off::kShaderBucket), g.sort_key = l.U16(shader + off::kShaderSortKey);
      if (head.path == Path::kMaterial) {
        for (uint32_t end = 0; end < 2; ++end) {
          g.first[end] = uint32_t(e->proto.draws.size());
          g.hot_first[end] = uint32_t(e->hot.size());
          l.hot = &e->hot;
          const bool ok = EmitGeometry(c, shader, fm.model, m, i, end != 0);
          l.hot = nullptr;
          g.hot_words[end] = uint32_t(e->hot.size()) - g.hot_first[end];
          if (!ok || l.bad || e->proto.status != Status::kOk)
            return refuse();
          const uint32_t n = uint32_t(e->proto.draws.size()) - g.first[end];
          if (n > 0xFFFFu || (end && n != g.count)) return refuse();
          g.count = uint16_t(n);
        }
      } else {
        Draw d;
        d.model_i = uint16_t(m), d.geometry_i = uint16_t(i), d.model = fm.model;
        d.first_reg = uint32_t(e->proto.regs.size()), d.first_tex = uint32_t(e->proto.textures.size());
        d.first_state = uint32_t(e->proto.states.size() / 2);
        const uint32_t geometry = l.VPtr(l.VPtr(fm.model + off::kModelGeometries) + 4 * i);
        if (l.bad || !ReadGeometry(c, geometry, &d) || e->proto.status != Status::kOk) return refuse();
        g.first[0] = g.first[1] = uint32_t(e->proto.draws.size()), g.count = 1;
        e->proto.draws.push_back(d);
      }
    }
  }
  if (l.bad || e->proto.draws.size() > 4 * kMaxDraws) return refuse();
  e->user.assign(e->proto.draws.size(), 0);
}

// The slot's fetch list: what the head reads (the model info's holder / pointer words, the drawable, its model
// list) and the lines of the entry's material words.
template <class M>
void FastFillSlot(const M& mem, const DrawList& head, uint32_t buffer_index, uint32_t models, uint32_t model_count,
                  FastEntry* e, FastSlot* slot) {
  *slot = FastSlot{};
  slot->draw_mode = head.draw_mode, slot->model_index = head.command.model_index;
  slot->path = head.path == Path::kMaterial ? 0 : 1, slot->buffer_index = uint8_t(buffer_index), slot->used = 1;
  slot->drawable = head.drawable, slot->shader_group = head.shader_group, slot->lod_list = head.lod_list;
  slot->models = models, slot->model_count = model_count;
  slot->entry = e, slot->refused = e->refused, slot->checked_frame = e->checked_frame;
  slot->own[0] = e->model.data(), slot->own[1] = e->geometry.data(), slot->own[2] = e->spheres.data();
  slot->own[3] = e->hot.data();
  uint32_t n = 0;
  const auto add = [slot, &n](uint32_t address) {
    if (address < 0x10000u) return;
    for (uint32_t i = 0; i < n; ++i)
      if ((slot->guest[i] ^ address) < 64u && (slot->guest[i] & ~63u) == (address & ~63u)) return;
    if (n < 12) slot->guest[n++] = address;
  };
  Loader<M> l{mem};
  add(head.model_info + off::kInfoHolder);
  if (const uint32_t holder = l.U32(head.model_info + off::kInfoHolder)) add(holder + off::kHolderDrawable);
  else add(l.U32(head.model_info + off::kInfoDrawablePtr));
  add(head.drawable), add(head.drawable + off::kDrawableLod), add(head.lod_list);
  for (size_t i = 0; i + 1 < e->hot.size() && n < 12; i += 2) add(e->hot[i]);
}

inline size_t FastSlotIndex(uint32_t model_index, uint32_t path, uint32_t draw_mode, uint32_t buffer_index, size_t mask) {
  uint64_t h = (uint64_t(model_index) << 32) | (draw_mode * 8u + path * 4u + buffer_index);
  h *= 0x9E3779B97F4A7C15ull;
  return size_t(h >> 40) & mask;
}

}  // namespace detail

// The command at `address`, through the cache.}  // namespace detail

// The command at `address`, through the cache. Returns out->head.status; out->fallback asks for BuildDrawList.
template <class M>
Status FastBuild(const M& mem, uint32_t address, FastCache* cache, FastOut* out) {
  FastCounters& n = cache->c;
  ++n.commands;
  out->draws.clear(), out->entry = nullptr, out->entry_mut = nullptr, out->fallback = false;
  DrawList& head = out->head;
  head.Clear();
  Loader<M> l{mem};
  // The early look: the slot of this command by its own bytes and three globals (the head reads them again and
  // has the last word). A hit starts the fetch of every line the head and the walk are about to read.
  FastSlot* found = nullptr;
  {
    Loader<M> peek{mem};
    const uint32_t model_index = peek.U16(address + off::kCmdModel), flags = peek.U8(address + off::kCmdFlags);
    uint32_t mode = peek.U32(kDrawMode);
    if (mode == 0xFFFFFFFFu) mode = peek.U32(kDrawModeSelect) ? peek.U32(kDrawModeA) : peek.U32(kDrawModeB);
    const uint32_t path = (flags & 3) == 0 && peek.U32(kForcedShader) == 0 ? 0 : 1;
    const uint32_t buffer_index = peek.U32(kBufferIndex);
    if (!peek.bad && buffer_index <= 3) {
      const size_t mask = cache->slots.size() - 1;
      size_t at = detail::FastSlotIndex(model_index, path, mode, buffer_index, mask);
      // (the head's first dependent load and the slot's second line, in parallel with the slot itself)
      if (const uint8_t* const info = mem.At(kModelInfoTable + 4 * model_index, 4)) QUEST_RAGE_PREFETCH(info);
      QUEST_RAGE_PREFETCH(reinterpret_cast<const uint8_t*>(&cache->slots[at]) + 64);
      for (uint32_t probe = 0; probe < 8; ++probe, at = (at + 1) & mask) {
        FastSlot& slot = cache->slots[at];
        if (!slot.used) break;
        if (slot.model_index != model_index || slot.draw_mode != mode || slot.path != path ||
            slot.buffer_index != buffer_index)
          continue;
        found = &slot;
        ++n.slot_hits;
        for (const void* own : slot.own)
          if (own) QUEST_RAGE_PREFETCH(own);
        for (const uint32_t guest : slot.guest) {
          if (!guest) break;
          if (const uint8_t* const p = mem.At(guest, 1)) QUEST_RAGE_PREFETCH(p);
        }
        break;
      }
    }
  }
  detail::Ctx<M> c{l, head, {}, {}, {}};
  uint32_t models = 0, model_count = 0;
  if (!BuildHead(l, address, &head, c, &models, &model_count)) return head.status;
  if (head.path == Path::kMaterial && l.U32(kDrawOverride)) return head.status = Status::kOverride;
  // (the early look and the head must agree on the key; if a global moved in between, look again below)
  if (found && (found->model_index != head.command.model_index || found->draw_mode != head.draw_mode ||
                found->path != (head.path == Path::kMaterial ? 0 : 1) || found->buffer_index != c.buffer_index))
    found = nullptr;

  // the entry of (model index, path, draw mode, buffer index): the slot found before the head, or a new one
  FastEntry* e = found ? found->entry : nullptr;
  if (!found) {
    if (cache->entries.size() >= cache->max_entries) cache->Clear();
    const size_t mask = cache->slots.size() - 1;
    size_t at = detail::FastSlotIndex(head.command.model_index, head.path == Path::kMaterial ? 0 : 1, head.draw_mode,
                                      c.buffer_index, mask);
    FastSlot* free_slot = nullptr;
    for (uint32_t probe = 0; probe < 8 && !free_slot && !e; ++probe, at = (at + 1) & mask) {
      FastSlot& slot = cache->slots[at];
      if (!slot.used) {
        free_slot = &slot;
      } else if (slot.model_index == head.command.model_index && slot.draw_mode == head.draw_mode &&
                 slot.path == (head.path == Path::kMaterial ? 0 : 1) && slot.buffer_index == c.buffer_index) {
        found = &slot, e = slot.entry;  // (the early look used other globals than the head read: rare)
      }
    }
    if (!e) {
      if (!free_slot) {  // eight slots in a row taken: start over (counted)
        cache->Clear();
        free_slot = &cache->slots[detail::FastSlotIndex(head.command.model_index, head.path == Path::kMaterial ? 0 : 1,
                                                       head.draw_mode, c.buffer_index, mask)];
      }
      cache->entries.push_back(std::make_unique<FastEntry>());
      e = cache->entries.back().get();
      detail::FastBuildEntry(mem, head, c.buffer_index, e);
      e->checked_frame = cache->frame;
      ++n.built;
      found = free_slot;
      detail::FastFillSlot(mem, head, c.buffer_index, models, model_count, e, found);
    }
  }
  const auto same_words = [&l, &n](const uint32_t* words, size_t count) {
    bool same = true;
    for (size_t i = 0; i + 1 < count && same; i += 2) same = l.U32(words[i]) == words[i + 1];
    n.vol_words += count / 2;
    if (l.bad) same = false, l.bad = false;
    return same;
  };
  // identity: the drawable still points at the same shader group and model list of the same length (the slot's
  // copy: no line of the entry is needed for it)
  if (found->drawable != head.drawable || found->shader_group != head.shader_group ||
      found->lod_list != head.lod_list || found->models != models || found->model_count != model_count) {
    detail::FastBuildEntry(mem, head, c.buffer_index, e);
    e->checked_frame = cache->frame;
    ++n.rebuilt_identity;
    detail::FastFillSlot(mem, head, c.buffer_index, models, model_count, e, found);
  } else if (cache->frame - found->checked_frame >= cache->full_period) {
    // every recorded word, in rotation (a refused entry too: it gets another chance when one of them moved)
    found->checked_frame = e->checked_frame = cache->frame;
    ++n.full_checks;
    if (!same_words(e->vol.data(), e->vol.size()) || !same_words(e->hot.data(), e->hot.size())) {
      detail::FastBuildEntry(mem, head, c.buffer_index, e);
      e->checked_frame = cache->frame;
      ++n.rebuilt_volatile;
      detail::FastFillSlot(mem, head, c.buffer_index, models, model_count, e, found);
    }
  }
  bool rebuilt_at_draw = false;
retry:
  out->draws.clear();
  if (found->refused) {
    ++n.fallback;
    out->fallback = true;
    return head.status;
  }
  out->entry = e, out->entry_mut = e;
  const uint8_t bucket = head.command.bucket;
  // (through the slot: see FastSlot::own; read again after every rebuild - the label above)
  const FastModel* const fmodel = static_cast<const FastModel*>(found->own[0]);
  const FastGeometry* const fgeometry = static_cast<const FastGeometry*>(found->own[1]);
  const float* const fspheres = static_cast<const float*>(found->own[2]);
  const uint32_t* const fhot = static_cast<const uint32_t*>(found->own[3]);
  const uint32_t fmodels = found->model_count;
  if (head.path == Path::kMaterial) {
    // sub_828D41A8 -> sub_828C4338 per model: culling, bucket filter, the "pass stays open" flag (WalkModel)
    for (uint32_t m = 0; m < fmodels; ++m) {
      const FastModel& fm = fmodel[m];
      if (!fm.model) continue;
      const uint32_t count = fm.geometry_count;
      const float* const sphere = fm.has_bounds ? fspheres + 4 * size_t(fm.first_sphere) : nullptr;
      uint32_t whole = 2;
      if (sphere && c.cull) {
        whole = SphereTest(c.world, c.frustum, c.k.one, sphere);
        if (whole == 0) continue;
        if (count == 1) whole = 2;
      }
      bool next_culled = false;
      if (whole != 2) next_culled = SphereTest(c.world, c.frustum, c.k.one, sphere + 4) == 0;
      for (uint32_t i = 0; i < count; ++i) {
        const bool culled = next_culled;
        if (whole != 2) {
          if (i + 1 < count) next_culled = SphereTest(c.world, c.frustum, c.k.one, sphere + 8 + 4 * i) == 0;
          if (culled) continue;
        }
        const FastGeometry& g = fgeometry[fm.first_geometry + i];
        if (g.bucket != bucket) continue;
        bool stays_open = false;
        if (i + 1 < count) stays_open = g.sort_key == fgeometry[fm.first_geometry + i + 1].sort_key && !next_culled;
        const uint32_t end = i + 1 == count || !stays_open ? 1 : 0;
        // the material's words of this geometry, now: a moved one rebuilds the entry and the walk starts again
        if (!same_words(fhot + g.hot_first[end], g.hot_words[end])) {
          if (rebuilt_at_draw) {  // (moved again under the rebuild: the full reader decides this command)
            ++n.fallback;
            out->fallback = true, out->entry = nullptr, out->entry_mut = nullptr, out->draws.clear();
            return head.status;
          }
          detail::FastBuildEntry(mem, head, c.buffer_index, e);
          e->checked_frame = cache->frame;
          ++n.rebuilt_hot;
          detail::FastFillSlot(mem, head, c.buffer_index, models, model_count, e, found);
          rebuilt_at_draw = true;
          goto retry;
        }
        for (uint32_t d = 0; d < g.count; ++d) out->draws.push_back(g.first[end] + d);
      }
    }
  } else {
    // sub_828CC1A0: models and geometries from the last to the first, bucket filter only
    for (uint32_t m = fmodels; m-- > 0;) {
      const FastModel& fm = fmodel[m];
      for (uint32_t i = fm.geometry_count; i-- > 0;) {
        const FastGeometry& g = fgeometry[fm.first_geometry + i];
        if (g.bucket == bucket) out->draws.push_back(g.first[0]);
      }
    }
  }
  if (out->draws.size() > kMaxDraws) {  // (BuildDrawList refuses such a command)
    ++n.fallback;
    out->fallback = true, out->entry = nullptr, out->entry_mut = nullptr;
    return head.status;
  }
  ++n.fast;
  return head.status;
}

// ---- the check: a fast result against BuildDrawList's list of the same command ----------------------------------------
enum FastDiff : uint32_t {
  kFastSame = 0,
  kFastStatus = 1,     // status / empty / path
  kFastHead = 2,       // drawable, draw mode, c0..c11, ambient, lighting word, upload flags, the stored quaternion
  kFastCount = 4,      // number of draws
  kFastGeometry = 8,   // a draw's place in the walk, buffers, declaration, primitive, index count
  kFastMaterial = 16,  // shader, pass, programs, D3D shaders, end flag
  kFastRegs = 32,      // the register writes' layout and sources (not the values)
  kFastTextures = 64,  // the texture binds
  kFastStates = 128,   // the pass's render states
};
inline uint32_t FastEqual(const FastOut& fast, const DrawList& full) {
  const DrawList& h = fast.head;
  uint32_t diff = 0;
  if (h.status != full.status || h.empty != full.empty) return kFastStatus;
  if (full.status != Status::kOk || full.empty != Empty::kNo) return 0;  // (nothing more was produced by either)
  if (h.path != full.path) diff |= kFastStatus;
  if (h.drawable != full.drawable || h.draw_mode != full.draw_mode || h.shader_group != full.shader_group ||
      std::memcmp(h.c0_11, full.c0_11, sizeof(h.c0_11)) != 0 || std::memcmp(h.quat, full.quat, sizeof(h.quat)) != 0 ||
      std::memcmp(h.ambient, full.ambient, sizeof(h.ambient)) != 0 || h.ambient_vs_reg != full.ambient_vs_reg ||
      h.ambient_ps_reg != full.ambient_ps_reg || h.light_word != full.light_word ||
      h.light_applies != full.light_applies || h.uploads != full.uploads ||
      h.ps_gets_transforms != full.ps_gets_transforms || h.view != full.view)
    diff |= kFastHead;
  if (!fast.entry || fast.draws.size() != full.draws.size()) return diff | kFastCount;
  const DrawList& p = fast.entry->proto;
  for (size_t j = 0; j < full.draws.size(); ++j) {
    const Draw& a = p.draws[fast.draws[j]];
    const Draw& b = full.draws[j];
    if (a.model_i != b.model_i || a.geometry_i != b.geometry_i || a.model != b.model || a.geometry != b.geometry ||
        a.alt_stream != b.alt_stream || a.decl != b.decl || a.decl_d3d != b.decl_d3d || a.vb != b.vb ||
        a.vb_d3d != b.vb_d3d || a.stride != b.stride || a.ib != b.ib || a.ib_d3d != b.ib_d3d ||
        a.index_count != b.index_count || a.primitive != b.primitive || a.primitive_d3d != b.primitive_d3d)
      diff |= kFastGeometry;
    if (a.pass_i != b.pass_i || a.end_flag != b.end_flag || a.shader != b.shader || a.effect != b.effect ||
        a.technique != b.technique || a.pass != b.pass || a.vs_program != b.vs_program ||
        a.ps_program != b.ps_program || a.vs_d3d != b.vs_d3d || a.ps_d3d != b.ps_d3d)
      diff |= kFastMaterial;
    if (a.reg_count != b.reg_count) {
      diff |= kFastRegs;
    } else {
      for (uint32_t i = 0; i < a.reg_count; ++i) {
        const RegWrite& x = p.regs[a.first_reg + i];
        const RegWrite& y = full.regs[b.first_reg + i];
        if (x.ps != y.ps || x.kind != y.kind || x.type != y.type || x.items != y.items || x.reg != y.reg ||
            x.vec4s != y.vec4s || x.param != y.param || x.source != y.source || x.slot != y.slot ||
            x.order != y.order)
          diff |= kFastRegs;
      }
    }
    if (a.tex_count != b.tex_count) {
      diff |= kFastTextures;
    } else {
      for (uint32_t i = 0; i < a.tex_count; ++i) {
        const TexBind& x = p.textures[a.first_tex + i];
        const TexBind& y = full.textures[b.first_tex + i];
        if (x.ps != y.ps || x.stage != y.stage || x.param != y.param || x.slot != y.slot || x.order != y.order ||
            x.texture != y.texture ||
            x.d3d_guess != y.d3d_guess || x.accessor != y.accessor || x.ref_getter != y.ref_getter ||
            x.d3d != y.d3d || x.inner_self != y.inner_self || x.d3d_known != y.d3d_known ||
            x.sampler_states != y.sampler_states || x.sampler_state_count != y.sampler_state_count)
          diff |= kFastTextures;
      }
    }
    if (a.state_count != b.state_count ||
        (a.state_count && std::memcmp(p.states.data() + 2 * size_t(a.first_state),
                                      full.states.data() + 2 * size_t(b.first_state), 8 * size_t(a.state_count)) != 0))
      diff |= kFastStates;
  }
  return diff;
}

}  // namespace quest_rage
