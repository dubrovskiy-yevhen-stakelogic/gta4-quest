// BAKE city (static night lamps baked, their dynamics lost, the overall look kept; default OFF, VR menu GRAPHICS >
// BAKED NIGHT LIGHT): the pilot's one-zone field (quest/bake/bake_field.h) grown into a STREAMED SET of tile fields
// over the city.
//
// On disk (<files>/bake_city/, written by quest/tools/bake/bk_city.py):
//   index.bks   the set: a global lattice origin G, the tile size (XY metres), two spacings h0 (fine) / h1 (coarse), and
//               per tile its lamps' support box and two BKF4 files (the same lamps at h0 and at h1)
//   t_<ix>_<iy>_<l>.bkf   one tile at level l: a BKF4 field (bake_field.h) of the lamps whose CENTRE lies in the tile,
//               its zone = the union of their support spheres, aligned to the level's brick lattice (4 h_l from G)
// Every lamp belongs to exactly one tile; a tile is resident at one level at most. So a lamp is either in the frame's
// snapshot (baked: its pairs leave the original AND the N5 lists, the field lights it) or not (title / N5 as before).
//
// At run time (bake_renderer.cpp, gta4_quest_bake != 0, FAR LAMPS live):
//   CityDesired   the tiles to hold around the camera: level 0 within r0 (XY distance to the tile's box), level 1 within
//                 r1, nearest first, inside the GPU budget (a tile that does not fit at level 0 is tried at level 1, then
//                 dropped - counted; its lamps stay title)
//   CityMerge     the resident tiles merged into ONE GPU image (a background worker writes it straight into the free one
//                 of two host-visible buffers): per level a dense page table (8^3 bricks per page) over the level's
//                 bricks, the pages (512 brick indices), one brick pool (125 nodes x uvec4, the BKF layout). Two tiles'
//                 bricks at the same lattice place (their supports overlap across the tile border) are SUMMED node by
//                 node (C1 / C2 / Camb added, each lobe's direction the luminance-weighted blend - the shader's own
//                 trilinear rule across nodes)
//   CitySnap      the immutable result: the image's headers, the baked lamps (key -> baked w), stats. The recorder takes
//                 one snapshot per frame (bake_renderer.cpp CityFrame): the classification (n5.inc) and the field draw
//                 (bake_draw.inc) of a frame use the same snapshot, so the removed set and the field always match.
//   SampleCity    the shader's evaluation (bake_field.frag bkSample) mirrored on the host (quest/bake/tests/).
// Pure C++ (no Vulkan, no guest memory); the worker thread and file IO are in CityStreamer below (a loader callback:
// the host test feeds it memory).
#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <climits>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

#include "bake/bake_field.h"

namespace quest_bake {

inline constexpr uint32_t kCityPageEdge = 8;                                          // bricks per page edge
inline constexpr uint32_t kCityPageWords = kCityPageEdge * kCityPageEdge * kCityPageEdge;  // 512
inline constexpr uint32_t kCityBrickWords = kBkfNodes * 4u;                           // 500 (125 uvec4)
inline constexpr uint32_t kCityMaxTableEntries = 1u << 22;                            // per level (16 MiB)
inline constexpr uint32_t kCityRetireFrames = 8;  // a buffer is rewritten only this many frames after its last use

// ---- the set index -------------------------------------------------------------------------------------------------
struct CityTile {
  int ix = 0, iy = 0;
  uint32_t lamps = 0;
  float box[6] = {0, 0, 0, 0, 0, 0};  // the lamps' support box (world, Z up)
  std::string file[2];                // level 0 / 1 file name (relative to the set dir; "" = none)
  uint64_t bytes[2] = {0, 0};
  uint32_t bricks[2] = {0, 0};
};
struct CityIndex {
  bool ok = false;
  std::string why;
  float g[3] = {0, 0, 0};  // the lattice origin
  float tile = 0.0f;
  float h[2] = {0, 0};
  uint64_t hash = 0;
  uint32_t lamps = 0;
  std::vector<CityTile> tiles;
};
// The text of index.bks:
//   # bake city v1 ...                                  (comments)
//   set g=<x>,<y>,<z> tile=<m> h0=<m> h1=<m> lamps=<n> tiles=<m> hash=<16 hex>
//   t <ix> <iy> <lamps> <x0> <y0> <z0> <x1> <y1> <z1> <file0> <bytes0> <bricks0> <file1> <bytes1> <bricks1>
// ("-" for a missing level file, bytes / bricks 0). Every value is checked; a malformed index is refused whole.
inline bool ParseCityIndex(const std::string& text, CityIndex& o) {
  o = CityIndex{};
  const auto refuse = [&](const std::string& why) {
    o.ok = false;
    o.why = why;
    o.tiles.clear();
    return false;
  };
  std::istringstream in(text);
  std::string line;
  bool have_set = false;
  uint32_t want_tiles = 0, lamp_sum = 0;
  while (std::getline(in, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.empty() || line[0] == '#') continue;
    if (line.rfind("set ", 0) == 0) {
      unsigned long long hash = 0;
      unsigned lamps = 0, tiles = 0;
      if (std::sscanf(line.c_str(), "set g=%f,%f,%f tile=%f h0=%f h1=%f lamps=%u tiles=%u hash=%llx", &o.g[0], &o.g[1],
                      &o.g[2], &o.tile, &o.h[0], &o.h[1], &lamps, &tiles, &hash) != 9)
        return refuse("set_line");
      for (float v : {o.g[0], o.g[1], o.g[2]})
        if (!std::isfinite(v)) return refuse("set_g");
      if (!(o.tile >= 16.0f && o.tile <= 4096.0f) || !(o.h[0] > 0.1f && o.h[0] <= 64.0f) ||
          !(o.h[1] >= o.h[0] && o.h[1] <= 64.0f))
        return refuse("set_sizes");
      o.lamps = lamps;
      o.hash = hash;
      want_tiles = tiles;
      have_set = true;
      continue;
    }
    if (line.rfind("t ", 0) == 0) {
      if (!have_set) return refuse("tile_before_set");
      CityTile t;
      char f0[128], f1[128];
      unsigned long long b0 = 0, b1 = 0;
      unsigned lamps = 0, k0 = 0, k1 = 0;
      if (std::sscanf(line.c_str(), "t %d %d %u %f %f %f %f %f %f %127s %llu %u %127s %llu %u", &t.ix, &t.iy, &lamps,
                      &t.box[0], &t.box[1], &t.box[2], &t.box[3], &t.box[4], &t.box[5], f0, &b0, &k0, f1, &b1,
                      &k1) != 15)
        return refuse("tile_line");
      t.lamps = lamps;
      for (int i = 0; i < 3; ++i)
        if (!std::isfinite(t.box[i]) || !std::isfinite(t.box[i + 3]) || !(t.box[i] < t.box[i + 3]))
          return refuse("tile_box");
      const auto name_ok = [](const char* n) {
        if (std::strcmp(n, "-") == 0) return true;
        const size_t len = std::strlen(n);
        if (len < 5 || std::strstr(n, "..") || std::strchr(n, '/') || std::strchr(n, '\\')) return false;
        return std::strcmp(n + len - 4, ".bkf") == 0;
      };
      if (!name_ok(f0) || !name_ok(f1)) return refuse("tile_file");
      t.file[0] = std::strcmp(f0, "-") ? f0 : "";
      t.file[1] = std::strcmp(f1, "-") ? f1 : "";
      t.bytes[0] = b0, t.bytes[1] = b1;
      t.bricks[0] = k0, t.bricks[1] = k1;
      if (t.file[0].empty() && t.file[1].empty()) return refuse("tile_no_file");
      if ((t.file[0].empty() != (b0 == 0)) || (t.file[1].empty() != (b1 == 0))) return refuse("tile_bytes");
      lamp_sum += lamps;
      o.tiles.push_back(std::move(t));
      continue;
    }
    return refuse("line");
  }
  if (!have_set) return refuse("no_set");
  if (o.tiles.size() != want_tiles) return refuse("tile_count");
  if (lamp_sum != o.lamps) return refuse("lamp_count");
  std::sort(o.tiles.begin(), o.tiles.end(), [](const CityTile& a, const CityTile& b) {
    return a.ix != b.ix ? a.ix < b.ix : a.iy < b.iy;
  });
  for (size_t i = 1; i < o.tiles.size(); ++i)
    if (o.tiles[i].ix == o.tiles[i - 1].ix && o.tiles[i].iy == o.tiles[i - 1].iy) return refuse("tile_dup");
  o.ok = true;
  return true;
}

// The XY distance of the camera to a tile's box (0 inside).
inline float CityTileDistance(const CityTile& t, const float cam[3]) {
  const float dx = std::max(std::max(t.box[0] - cam[0], cam[0] - t.box[3]), 0.0f);
  const float dy = std::max(std::max(t.box[1] - cam[1], cam[1] - t.box[4]), 0.0f);
  return std::sqrt(dx * dx + dy * dy);
}

// ---- the desired set ------------------------------------------------------------------------------------------------
struct CityItem {
  uint32_t tile = 0;  // index into CityIndex::tiles
  uint8_t level = 0;
  float dist = 0.0f;
  bool operator==(const CityItem& o) const { return tile == o.tile && level == o.level; }
};
struct CityWant {
  std::vector<CityItem> items;  // nearest first
  uint64_t est_bytes = 0;
  uint32_t demoted = 0, dropped = 0;  // level 0 -> 1 for the budget / not resident for the budget
};
// A tile's estimated GPU bytes at a level: its bricks, one page per 64 bricks + 2 (a page is 2 KiB).
inline uint64_t CityItemBytes(const CityTile& t, int l) {
  return uint64_t(t.bricks[l]) * kCityBrickWords * 4u + (uint64_t(t.bricks[l]) / 64u + 2u) * kCityPageWords * 4u;
}
inline CityWant CityDesired(const CityIndex& idx, const float cam[3], float r0, float r1, uint64_t budget) {
  CityWant w;
  std::vector<std::pair<float, uint32_t>> order;
  for (uint32_t i = 0; i < idx.tiles.size(); ++i) {
    const float d = CityTileDistance(idx.tiles[i], cam);
    if (d <= std::max(r0, r1)) order.emplace_back(d, i);
  }
  std::sort(order.begin(), order.end());
  for (const auto& [d, i] : order) {
    const CityTile& t = idx.tiles[i];
    int l = (d <= r0 && !t.file[0].empty()) ? 0 : (d <= r1 && !t.file[1].empty()) ? 1 : -1;
    if (l < 0) continue;
    if (l == 0 && w.est_bytes + CityItemBytes(t, 0) > budget && d <= r1 && !t.file[1].empty()) {
      l = 1;
      ++w.demoted;
    }
    if (w.est_bytes + CityItemBytes(t, l) > budget) {
      ++w.dropped;
      continue;
    }
    w.est_bytes += CityItemBytes(t, l);
    w.items.push_back(CityItem{i, uint8_t(l), d});
  }
  return w;
}

// ---- RGB9E5 / octahedral snorm8 (bk_field.py rgb9e5 / oct8_encode; the merge's re-encode) ---------------------------
inline uint32_t Rgb9e5(const float c_in[3]) {
  float c[3];
  for (int i = 0; i < 3; ++i) {
    float v = c_in[i];
    if (!(v > 0.0f)) v = 0.0f;  // (NaN / negative -> 0)
    c[i] = std::min(v, 65408.0f);
  }
  const float mx = std::max(c[0], std::max(c[1], c[2]));
  int e = int(std::max(-16.0f, std::floor(std::log2(std::max(mx, 1e-30f))))) + 1 + 15;
  e = std::clamp(e, 0, 31);
  double scale = std::ldexp(1.0, e - 15 - 9);
  double m[3];
  for (int i = 0; i < 3; ++i) m[i] = std::floor(double(c[i]) / scale + 0.5);
  if (std::max(m[0], std::max(m[1], m[2])) >= 512.0) {
    ++e;
    scale = std::ldexp(1.0, e - 15 - 9);
  }
  uint32_t q[3];
  for (int i = 0; i < 3; ++i) q[i] = uint32_t(std::clamp(std::floor(double(c[i]) / scale + 0.5), 0.0, 511.0));
  return q[0] | (q[1] << 9) | (q[2] << 18) | (uint32_t(std::clamp(e, 0, 31)) << 27);
}
inline uint32_t Oct8Encode(const float d_in[3]) {
  const float s = std::fabs(d_in[0]) + std::fabs(d_in[1]) + std::fabs(d_in[2]);
  const float k = 1.0f / std::max(s, 1e-30f);
  const float x = d_in[0] * k, y = d_in[1] * k, z = d_in[2] * k;
  const float ox = z < 0.0f ? (1.0f - std::fabs(y)) * (x >= 0.0f ? 1.0f : -1.0f) : x;
  const float oy = z < 0.0f ? (1.0f - std::fabs(x)) * (y >= 0.0f ? 1.0f : -1.0f) : y;
  const int qx = int(std::clamp(std::nearbyint(ox * 127.0f), -127.0f, 127.0f));
  const int qy = int(std::clamp(std::nearbyint(oy * 127.0f), -127.0f, 127.0f));
  return (uint32_t(qx) & 0xFFu) | ((uint32_t(qy) & 0xFFu) << 8);
}
// Sums node b into the accumulator (c1, c2, camb, v1 = lum(C1) d1, v2 = lum(C2) d2).
struct NodeAcc {
  float c1[3] = {0, 0, 0}, c2[3] = {0, 0, 0}, ca[3] = {0, 0, 0}, v1[3] = {0, 0, 0}, v2[3] = {0, 0, 0};
  void Add(const uint32_t q[4]) {
    float a[3], b[3], c[3], o1[3], o2[3];
    Un9e5(q[0], a);
    Un9e5(q[1], b);
    Un9e5(q[2], c);
    Oct8Decode(q[3] & 0xFFFFu, o1);
    Oct8Decode(q[3] >> 16, o2);
    const float la = 0.2126f * a[0] + 0.7152f * a[1] + 0.0722f * a[2];
    const float lb = 0.2126f * b[0] + 0.7152f * b[1] + 0.0722f * b[2];
    for (int i = 0; i < 3; ++i) {
      c1[i] += a[i];
      c2[i] += b[i];
      ca[i] += c[i];
      v1[i] += la * o1[i];
      v2[i] += lb * o2[i];
    }
  }
  void Encode(uint32_t q[4]) const {
    q[0] = Rgb9e5(c1);
    q[1] = Rgb9e5(c2);
    q[2] = Rgb9e5(ca);
    const auto dir = [](const float v[3]) {
      const float l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
      float d[3] = {0.0f, 0.0f, 1.0f};
      if (l > 0.0f)
        for (int i = 0; i < 3; ++i) d[i] = v[i] / l;
      return Oct8Encode(d);
    };
    q[3] = dir(v1) | (dir(v2) << 16);
  }
};

// ---- the merged image -----------------------------------------------------------------------------------------------
struct CityLevelHdr {
  bool present = false;
  float origin[3] = {0, 0, 0};  // the world position of the page table's min corner
  float h = 0.0f;
  uint32_t pdim[3] = {0, 0, 0};  // pages
  uint32_t table_word = 0;       // the table's first word (u32 index into the image)
  uint32_t bricks = 0, tiles = 0, lamps = 0;
};
// (LIVE FIELD, live_field.h) the snapshot of a live image: two dense camera-centred cascades built from the frame's own
// lamps (words = cascade 0's nodes then cascade 1's; lv / page_word / node_base unused)
struct LiveHdr {
  bool on = false;
  float origin[2][3] = {{0, 0, 0}, {0, 0, 0}};
  float h[2] = {0, 0};
  uint32_t lit = 0, offered = 0;  // nodes with light; the static lamps offered (lamp_w = those inside)
};
struct CitySnap {
  LiveHdr live;
  uint64_t gen = 0;
  int buf = -1;              // the ring buffer holding the image (CityStreamer); -1 none
  const uint32_t* words = nullptr;  // the image (inside that buffer)
  uint32_t word_count = 0;
  CityLevelHdr lv[2];
  uint32_t page_word = 0, node_base = 0, npages = 0, nbricks = 0, merged = 0;
  std::unordered_map<uint64_t, float> lamp_w;  // baked lamp key -> its baked w (-1 unknown)
  std::vector<CityItem> items;
  uint32_t demoted = 0, dropped = 0, failed = 0;  // CityWant's + tiles refused (load / parse / lattice)
  float cam[3] = {0, 0, 0};
  uint64_t build_us = 0;
  std::string note;
  bool Has(uint64_t key) const { return lamp_w.count(key) != 0; }
  uint32_t Lamps() const { return uint32_t(lamp_w.size()); }
  uint64_t Bytes() const { return uint64_t(word_count) * 4u; }
};

namespace detail {
inline int64_t FloorDiv(int64_t a, int64_t b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }
inline uint64_t BrickKey(int l, int64_t x, int64_t y, int64_t z) {
  const auto u = [](int64_t v) { return uint64_t(v + (int64_t(1) << 20)) & 0x1FFFFFull; };
  return (uint64_t(l) << 63) | (u(x) << 42) | (u(y) << 21) | u(z);
}
}  // namespace detail

// Merges the fields (fields[i] at level levels[i]) into out[0..cap_words). Returns false (o.note = why) when a field is
// off the set's lattice / spacing, a level's page table is too big, or the image does not fit in cap_words.
inline bool CityMerge(const CityIndex& idx, const std::vector<const BakeField*>& fields, const std::vector<uint8_t>& levels,
                      uint32_t* out, size_t cap_words, CitySnap& o) {
  using detail::FloorDiv;
  struct Src {
    const BakeField* f;
    uint32_t brick;
  };
  struct Brick {
    int l;
    int64_t g[3];
    std::vector<Src> src;
  };
  std::vector<Brick> bricks;
  std::unordered_map<uint64_t, uint32_t> at;
  int64_t bmin[2][3], bmax[2][3];
  for (int l = 0; l < 2; ++l)
    for (int i = 0; i < 3; ++i) bmin[l][i] = INT64_MAX, bmax[l][i] = INT64_MIN;
  for (size_t k = 0; k < fields.size(); ++k) {
    const BakeField& f = *fields[k];
    const int l = levels[k];
    if (l < 0 || l > 1 || !f.ok) return o.note = "field", false;
    const double h = idx.h[l];
    if (std::fabs(double(f.spacing) - h) > 1e-4 * h) return o.note = "spacing", false;
    const double bs = 4.0 * h;
    int64_t base[3];
    for (int i = 0; i < 3; ++i) {
      const double v = (double(f.origin[i]) - double(idx.g[i])) / bs;
      base[i] = int64_t(std::llround(v));
      if (std::fabs(v - double(base[i])) > 1e-3) return o.note = "lattice", false;
    }
    for (uint32_t z = 0; z < f.bdim[2]; ++z)
      for (uint32_t y = 0; y < f.bdim[1]; ++y)
        for (uint32_t x = 0; x < f.bdim[0]; ++x) {
          const uint32_t b = f.gpu[(size_t(z) * f.bdim[1] + y) * f.bdim[0] + x];
          if (b == kBkfEmpty) continue;
          const int64_t g[3] = {base[0] + x, base[1] + y, base[2] + z};
          const uint64_t key = detail::BrickKey(l, g[0], g[1], g[2]);
          auto it = at.find(key);
          if (it == at.end()) {
            it = at.emplace(key, uint32_t(bricks.size())).first;
            bricks.push_back(Brick{l, {g[0], g[1], g[2]}, {}});
            for (int i = 0; i < 3; ++i) bmin[l][i] = std::min(bmin[l][i], g[i]), bmax[l][i] = std::max(bmax[l][i], g[i]);
          }
          bricks[it->second].src.push_back(Src{&f, b});
        }
  }
  // the pages per level
  const int64_t PE = kCityPageEdge;
  std::map<std::tuple<int, int64_t, int64_t, int64_t>, uint32_t> pages;
  for (const Brick& b : bricks)
    pages.emplace(std::make_tuple(b.l, FloorDiv(b.g[0], PE), FloorDiv(b.g[1], PE), FloorDiv(b.g[2], PE)), 0u);
  uint32_t pi = 0;
  for (auto& kv : pages) kv.second = pi++;
  // layout: table L0, table L1, pages, (pad) bricks
  size_t wpos = 0;
  int64_t pmin[2][3] = {};
  for (int l = 0; l < 2; ++l) {
    CityLevelHdr& L = o.lv[l];
    L = CityLevelHdr{};
    if (bmin[l][0] == INT64_MAX) continue;
    uint64_t n = 1;
    for (int i = 0; i < 3; ++i) {
      pmin[l][i] = FloorDiv(bmin[l][i], PE);
      const int64_t d = FloorDiv(bmax[l][i], PE) - pmin[l][i] + 1;
      L.pdim[i] = uint32_t(d);
      n *= uint64_t(d);
    }
    if (n > kCityMaxTableEntries) return o.note = "table", false;
    L.present = true;
    L.h = idx.h[l];
    for (int i = 0; i < 3; ++i)
      L.origin[i] = float(double(idx.g[i]) + double(pmin[l][i]) * double(PE) * 4.0 * double(idx.h[l]));
    L.table_word = uint32_t(wpos);
    wpos += size_t(n);
  }
  const size_t page_word = wpos;
  wpos += pages.size() * kCityPageWords;
  wpos = (wpos + 3u) & ~size_t(3);
  const size_t node_word = wpos;
  wpos += bricks.size() * kCityBrickWords;
  if (wpos > cap_words) return o.note = "budget", false;
  // tables + pages: empty, then filled
  std::fill(out, out + node_word, kBkfEmpty);
  for (const auto& kv : pages) {
    const int l = std::get<0>(kv.first);
    const CityLevelHdr& L = o.lv[l];
    const int64_t p[3] = {std::get<1>(kv.first) - pmin[l][0], std::get<2>(kv.first) - pmin[l][1],
                          std::get<3>(kv.first) - pmin[l][2]};
    out[L.table_word + size_t((p[2] * L.pdim[1] + p[1]) * L.pdim[0] + p[0])] = kv.second;
  }
  uint32_t merged = 0;
  for (uint32_t bi = 0; bi < bricks.size(); ++bi) {
    const Brick& b = bricks[bi];
    const uint32_t page =
        pages.at(std::make_tuple(b.l, FloorDiv(b.g[0], PE), FloorDiv(b.g[1], PE), FloorDiv(b.g[2], PE)));
    const int64_t lb[3] = {b.g[0] - FloorDiv(b.g[0], PE) * PE, b.g[1] - FloorDiv(b.g[1], PE) * PE,
                           b.g[2] - FloorDiv(b.g[2], PE) * PE};
    out[page_word + size_t(page) * kCityPageWords + size_t((lb[2] * PE + lb[1]) * PE + lb[0])] = bi;
    uint32_t* dst = out + node_word + size_t(bi) * kCityBrickWords;
    if (b.src.size() == 1) {
      const Src& s = b.src[0];
      std::memcpy(dst, s.f->gpu.data() + (size_t(s.f->node_base) + size_t(s.brick) * kBkfNodes) * 4u,
                  kCityBrickWords * 4u);
      continue;
    }
    ++merged;
    for (uint32_t n = 0; n < kBkfNodes; ++n) {
      NodeAcc acc;
      for (const Src& s : b.src) acc.Add(s.f->gpu.data() + (size_t(s.f->node_base) + size_t(s.brick) * kBkfNodes + n) * 4u);
      acc.Encode(dst + size_t(n) * 4u);
    }
  }
  for (int l = 0; l < 2; ++l) o.lv[l].bricks = 0;
  for (const Brick& b : bricks) ++o.lv[b.l].bricks;
  o.words = out;
  o.word_count = uint32_t(wpos);
  o.page_word = uint32_t(page_word);
  o.node_base = uint32_t(node_word / 4u);
  o.npages = uint32_t(pages.size());
  o.nbricks = uint32_t(bricks.size());
  o.merged = merged;
  o.lamp_w.clear();
  for (size_t k = 0; k < fields.size(); ++k) {
    const BakeField& f = *fields[k];
    ++o.lv[levels[k]].tiles;
    o.lv[levels[k]].lamps += uint32_t(f.keys.size());
    for (size_t i = 0; i < f.keys.size(); ++i) o.lamp_w[f.keys[i]] = i < f.lamp_w.size() ? f.lamp_w[i] : -1.0f;
  }
  o.note = "ok";
  return true;
}

// ---- the shader's evaluation (bake_field.frag bkCity), host mirror ---------------------------------------------------
// Accumulates level l's trilinear sample at P into the outputs (c sums, v = lum-weighted direction sums); false = miss.
inline bool SampleCityLevel(const CitySnap& s, int l, const float P[3], float c1[3], float c2[3], float ca[3], float v1[3],
                            float v2[3]) {
  const CityLevelHdr& L = s.lv[l];
  if (!L.present || !s.words) return false;
  const float inv_h = 1.0f / L.h;
  float f[3], bf[3];
  for (int i = 0; i < 3; ++i) {
    f[i] = (P[i] - L.origin[i]) * inv_h;
    bf[i] = std::floor(f[i] * 0.25f);
  }
  float pg[3];
  for (int i = 0; i < 3; ++i) {
    pg[i] = std::floor(bf[i] * (1.0f / 8.0f));
    if (pg[i] < 0.0f || pg[i] >= float(L.pdim[i])) return false;
  }
  const uint32_t p[3] = {uint32_t(pg[0]), uint32_t(pg[1]), uint32_t(pg[2])};
  const uint32_t pi = s.words[L.table_word + (p[2] * L.pdim[1] + p[1]) * L.pdim[0] + p[0]];
  if (pi >= s.npages) return false;
  const uint32_t lb[3] = {uint32_t(bf[0] - 8.0f * pg[0]), uint32_t(bf[1] - 8.0f * pg[1]), uint32_t(bf[2] - 8.0f * pg[2])};
  const uint32_t bi = s.words[s.page_word + pi * kCityPageWords + (lb[2] * 8u + lb[1]) * 8u + lb[0]];
  if (bi >= s.nbricks) return false;
  uint32_t i0[3];
  float t[3];
  for (int i = 0; i < 3; ++i) {
    const float lf = f[i] - 4.0f * bf[i];
    i0[i] = uint32_t(std::fmin(std::fmax(std::floor(lf), 0.0f), 3.0f));
    t[i] = std::fmin(std::fmax(lf - float(i0[i]), 0.0f), 1.0f);
  }
  const size_t nb = (size_t(s.node_base) + size_t(bi) * kBkfNodes) * 4u;
  for (uint32_t k = 0; k < 8; ++k) {
    const uint32_t dx = k & 1u, dy = (k >> 1) & 1u, dz = k >> 2;
    const float w = (dx ? t[0] : 1 - t[0]) * (dy ? t[1] : 1 - t[1]) * (dz ? t[2] : 1 - t[2]);
    const uint32_t n = ((i0[2] + dz) * 5u + (i0[1] + dy)) * 5u + (i0[0] + dx);
    const uint32_t* q = s.words + nb + size_t(n) * 4u;
    float a[3], b[3], c[3], o1[3], o2[3];
    Un9e5(q[0], a);
    Un9e5(q[1], b);
    Un9e5(q[2], c);
    Oct8Decode(q[3] & 0xFFFFu, o1);
    Oct8Decode(q[3] >> 16, o2);
    const float la = 0.2126f * a[0] + 0.7152f * a[1] + 0.0722f * a[2];
    const float lb2 = 0.2126f * b[0] + 0.7152f * b[1] + 0.0722f * b[2];
    for (int i = 0; i < 3; ++i) {
      c1[i] += w * a[i];
      c2[i] += w * b[i];
      ca[i] += w * c[i];
      v1[i] += w * la * o1[i];
      v2[i] += w * lb2 * o2[i];
    }
  }
  return true;
}
// E(P, n) of the snapshot (both levels summed; false = no field there)
inline bool EvalCity(const CitySnap& s, const float P[3], const float n[3], float E[3]) {
  float c1[3] = {0, 0, 0}, c2[3] = {0, 0, 0}, ca[3] = {0, 0, 0}, v1[3] = {0, 0, 0}, v2[3] = {0, 0, 0};
  const bool a = SampleCityLevel(s, 0, P, c1, c2, ca, v1, v2);
  const bool b = SampleCityLevel(s, 1, P, c1, c2, ca, v1, v2);
  for (int i = 0; i < 3; ++i) E[i] = 0.0f;
  if (!a && !b) return false;
  const auto nd = [&](const float v[3]) {
    const float l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    return l > 0.0f ? std::fmin(std::fmax((n[0] * v[0] + n[1] * v[1] + n[2] * v[2]) / l, 0.0f), 1.0f) : n[2] > 0 ? std::fmin(n[2], 1.0f) : 0.0f;
  };
  const float s1 = nd(v1), s2 = nd(v2);
  for (int i = 0; i < 3; ++i) E[i] = c1[i] * s1 + c2[i] * s2 + ca[i];
  return true;
}

// ---- the uniform block of the city draw (set 2 binding 0, std140 uvec4 q[16]; bake_field.frag) -----------------------
//   q[0..3]  the analytic ray map            q[4..7]  PS c12, c15, c208, c209 (the list header's first 4 vec4)
//   q[8]     L0 origin xyz, 1 / h             q[9]     L0 page dims xyz, table word
//   q[10]    L1 origin xyz, 1 / h             q[11]    L1 page dims xyz, table word
//   q[12]    page word, node base (uvec4), flags, level mask (bit 0 L0, bit 1 L1)
//   q[13]    gain (float), npages, nbricks, 0
inline void PackCityBlock(const CitySnap& s, const float ray[16], const uint32_t ps_words[16], float gain, uint32_t flags,
                          uint32_t out[kBakeBlockWords]) {
  std::memset(out, 0, kBakeBlockWords * 4u);
  std::memcpy(out, ray, 64);
  std::memcpy(out + 16, ps_words, 64);
  uint32_t mask = 0;
  for (int l = 0; l < 2; ++l) {
    const CityLevelHdr& L = s.lv[l];
    if (!L.present) continue;
    mask |= 1u << l;
    const float h[4] = {L.origin[0], L.origin[1], L.origin[2], 1.0f / L.h};
    std::memcpy(out + 32 + 8 * l, h, 16);
    out[36 + 8 * l] = L.pdim[0];
    out[37 + 8 * l] = L.pdim[1];
    out[38 + 8 * l] = L.pdim[2];
    out[39 + 8 * l] = L.table_word;
  }
  out[48] = s.page_word;
  out[49] = s.node_base;
  out[50] = flags;
  out[51] = mask;
  std::memcpy(out + 52, &gain, 4);
  out[53] = s.npages;
  out[54] = s.nbricks;
}

// ---- the streamer ---------------------------------------------------------------------------------------------------
// One per process. The recorder thread calls Frame() once per D frame (never blocks on IO: a short mutex); one worker
// thread loads / parses / merges. Two image buffers (host-visible, mapped; SetBuffers): the worker writes only into the
// buffer that no frame in flight reads (its last use kCityRetireFrames frames ago).
class CityStreamer {
 public:
  using Loader = std::function<bool(const std::string& name, std::vector<uint8_t>& out)>;
  struct Config {
    float r0 = 300.0f, r1 = 1500.0f, move_m = 24.0f;
    uint64_t budget = 48ull << 20;  // bytes per image buffer
  };
  ~CityStreamer() { Stop(); }
  // Once: the index and the loader. false (Status) when the index is refused.
  bool Init(const std::string& index_text, Loader load, std::string& log) {
    std::lock_guard<std::mutex> lk(mu_);
    ParseCityIndex(index_text, idx_);
    load_ = std::move(load);
    char b[256];
    if (!idx_.ok) {
      std::snprintf(b, sizeof(b), "bake-city: index REFUSED (%s) - the bake stays off", idx_.why.c_str());
    } else {
      uint64_t by[2] = {0, 0};
      for (const CityTile& t : idx_.tiles) by[0] += t.bytes[0], by[1] += t.bytes[1];
      std::snprintf(b, sizeof(b),
                    "bake-city: index ok: %zu tiles, %u lamps, tile %.0f m, h %.2f / %.2f m, files %.1f / %.1f MiB, "
                    "hash %016llx",
                    idx_.tiles.size(), idx_.lamps, idx_.tile, idx_.h[0], idx_.h[1], double(by[0]) / (1 << 20),
                    double(by[1]) / (1 << 20), (unsigned long long)idx_.hash);
    }
    log = b;
    return idx_.ok;
  }
  // The single-field pilot form (<files>/bake_field.bkf): one tile, level 0, always resident.
  bool InitSingle(const std::string& name, const BakeField& f, Loader load, std::string& log) {
    std::ostringstream s;
    char b[512];
    std::snprintf(b, sizeof(b), "set g=%.9g,%.9g,%.9g tile=4096 h0=%.9g h1=%.9g lamps=%zu tiles=1 hash=%016llx\n",
                  f.origin[0], f.origin[1], f.origin[2], f.spacing, f.spacing, f.keys.size(),
                  (unsigned long long)f.hash);
    s << b;
    std::snprintf(b, sizeof(b), "t 0 0 %zu %.9g %.9g %.9g %.9g %.9g %.9g %s %llu %u - 0 0\n", f.keys.size(), f.zone[0],
                  f.zone[1], f.zone[2], f.zone[3], f.zone[4], f.zone[5], name.c_str(),
                  (unsigned long long)f.GpuBytes(), f.bricks);
    s << b;
    single_ = true;
    return Init(s.str(), std::move(load), log);
  }
  void Configure(const Config& c) {
    std::lock_guard<std::mutex> lk(mu_);
    if (single_) {
      cfg_ = c;
      cfg_.r0 = cfg_.r1 = 1e9f;  // (the pilot's field: always resident; the caller sizes the budget to it)
    } else {
      cfg_ = c;
    }
  }
  uint64_t Budget() const { return cfg_.budget; }
  bool ok() const { return idx_.ok; }
  const CityIndex& index() const { return idx_; }
  // The two image buffers (mapped, cap bytes each). Once, before the first Frame() that should stream.
  void SetBuffers(uint32_t* b0, uint32_t* b1, size_t cap_bytes) {
    std::lock_guard<std::mutex> lk(mu_);
    buf_[0] = b0, buf_[1] = b1;
    cap_words_ = cap_bytes / 4u;
  }
  // Recorder thread, once per D frame: adopts a finished image, starts a job when the camera's set changed and a buffer
  // is free, returns the frame's snapshot (nullptr: none yet). `log` gets one line when something happened.
  std::shared_ptr<const CitySnap> Frame(const float cam[3], uint64_t frame, std::string* log) {
    std::unique_lock<std::mutex> lk(mu_);
    if (!idx_.ok || !buf_[0] || !buf_[1]) return active_;
    if (ready_) {
      const int old = active_ ? active_->buf : -1;
      if (old >= 0) free_at_[old] = frame + kCityRetireFrames;
      active_ = std::move(ready_);
      ready_.reset();
      if (log) *log = Describe("adopted", *active_);
    }
    const bool moved = !have_want_ || Dist2(cam, want_cam_) > cfg_.move_m * cfg_.move_m;
    if (moved) {
      want_ = CityDesired(idx_, cam, cfg_.r0, cfg_.r1, cfg_.budget);
      for (int i = 0; i < 3; ++i) want_cam_[i] = cam[i];
      have_want_ = true;
    }
    const bool same_active = active_ && active_->items == want_.items;
    const bool same_job = busy_ && job_items_ == want_.items;
    if (!busy_ && !same_active && !same_job && (!last_failed_ || moved)) {
      const int b = active_ ? 1 - active_->buf : 0;
      if (frame >= free_at_[b]) {
        busy_ = true;
        last_failed_ = false;
        job_items_ = want_.items;
        job_.items = want_.items;
        job_.demoted = want_.demoted;
        job_.dropped = want_.dropped;
        job_.buf = b;
        for (int i = 0; i < 3; ++i) job_.cam[i] = cam[i];
        job_.gen = ++gen_;
        has_job_ = true;
        if (!worker_.joinable()) worker_ = std::thread([this] { Run(); });
        cv_.notify_one();
      }
    }
    return active_;
  }
  // The buffers go away (the renderer's teardown): waits for the worker, forgets the buffers and every snapshot in them.
  void DropBuffers() {
    std::unique_lock<std::mutex> lk(mu_);
    idle_cv_.wait(lk, [&] { return !busy_; });
    buf_[0] = buf_[1] = nullptr;
    cap_words_ = 0;
    active_.reset();
    ready_.reset();
    free_at_[0] = free_at_[1] = 0;
    have_want_ = false;
  }
  // Blocks until the worker is idle (host tests only).
  void WaitIdle() {
    std::unique_lock<std::mutex> lk(mu_);
    idle_cv_.wait(lk, [&] { return !busy_; });
  }
  void Stop() {
    {
      std::lock_guard<std::mutex> lk(mu_);
      stop_ = true;
    }
    cv_.notify_all();
    if (worker_.joinable()) worker_.join();
  }
  std::string Status() const {
    std::lock_guard<std::mutex> lk(mu_);
    if (!idx_.ok) return "refused:" + idx_.why;
    if (!active_) return busy_ ? "loading" : last_failed_ ? "failed:" + last_note_ : "idle";
    char b[160];
    std::snprintf(b, sizeof(b), "ok:gen%llu:t%u/%u:l%u:b%u:%.1fMiB:drop%u", (unsigned long long)active_->gen,
                  active_->lv[0].tiles, active_->lv[1].tiles, active_->Lamps(), active_->nbricks,
                  double(active_->Bytes()) / (1 << 20), active_->dropped + active_->failed);
    return b;
  }
  static std::string Describe(const char* what, const CitySnap& s) {
    char b[400];
    std::snprintf(b, sizeof(b),
                  "bake-city: %s gen %llu buf %d at %.0f,%.0f,%.0f: tiles L0 %u L1 %u (demoted %u dropped %u failed %u), "
                  "lamps %u, bricks %u (merged %u) pages %u, %.2f MiB, built %.1f ms (%s)",
                  what, (unsigned long long)s.gen, s.buf, s.cam[0], s.cam[1], s.cam[2], s.lv[0].tiles, s.lv[1].tiles,
                  s.demoted, s.dropped, s.failed, s.Lamps(), s.nbricks, s.merged, s.npages,
                  double(s.Bytes()) / (1 << 20), double(s.build_us) / 1000.0, s.note.c_str());
    return b;
  }

 private:
  struct Job {
    std::vector<CityItem> items;
    uint32_t demoted = 0, dropped = 0;
    int buf = 0;
    float cam[3] = {0, 0, 0};
    uint64_t gen = 0;
  };
  static float Dist2(const float a[3], const float b[3]) {
    const float dx = a[0] - b[0], dy = a[1] - b[1];
    return dx * dx + dy * dy;
  }
  void Run() {
    std::unique_lock<std::mutex> lk(mu_);
    for (;;) {
      cv_.wait(lk, [&] { return stop_ || has_job_; });
      if (stop_) return;
      Job job = job_;
      has_job_ = false;
      uint32_t* dst = buf_[job.buf];
      const size_t cap = cap_words_;
      lk.unlock();
      auto snap = Build(job, dst, cap);
      lk.lock();
      busy_ = false;
      if (snap) {
        ready_ = std::move(snap);
      } else {
        last_failed_ = true;
      }
      idle_cv_.notify_all();
    }
  }
  // Worker: load / parse what the job needs (the cache keeps parsed tiles), merge; a too-big image drops the farthest
  // item and retries. nullptr when nothing could be built.
  std::shared_ptr<CitySnap> Build(Job job, uint32_t* dst, size_t cap) {
    const auto t0 = std::chrono::steady_clock::now();
    auto s = std::make_shared<CitySnap>();
    s->gen = job.gen;
    s->buf = job.buf;
    s->demoted = job.demoted;
    s->dropped = job.dropped;
    for (int i = 0; i < 3; ++i) s->cam[i] = job.cam[i];
    std::vector<CityItem> items;
    std::vector<const BakeField*> fields;
    std::vector<uint8_t> levels;
    std::map<std::pair<uint32_t, int>, std::shared_ptr<BakeField>> keep;
    for (const CityItem& it : job.items) {
      const auto key = std::make_pair(it.tile, int(it.level));
      auto c = cache_.find(key);
      std::shared_ptr<BakeField> f;
      if (c != cache_.end()) {
        f = c->second;
      } else {
        std::vector<uint8_t> img;
        const std::string& name = idx_.tiles[it.tile].file[it.level];
        f = std::make_shared<BakeField>();
        if (!load_ || !load_(name, img) || !ParseBakeField(img.data(), img.size(), *f)) {
          ++s->failed;
          last_note_ = "tile " + name + " " + (f->why.empty() ? "unreadable" : f->why);
          continue;
        }
      }
      keep[key] = f;
      items.push_back(it);
      fields.push_back(f.get());
      levels.push_back(it.level);
    }
    cache_ = std::move(keep);  // (only the tiles of this image stay parsed)
    for (;;) {
      if (fields.empty()) {
        s->note = "empty";
        s->words = dst;
        s->word_count = 0;
        break;
      }
      if (CityMerge(idx_, fields, levels, dst, cap, *s)) break;
      if (s->note != "budget") {
        last_note_ = s->note;
        return nullptr;
      }
      fields.pop_back();  // the farthest
      levels.pop_back();
      items.pop_back();
      ++s->dropped;
    }
    s->items = items;
    s->build_us = uint64_t(
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count());
    // the job's identity is the WANTED list (so Frame() does not restart it); the snapshot keeps what it holds
    s->items = job.items;
    if (items.size() != job.items.size()) s->note += " (partial)";
    return s;
  }

  mutable std::mutex mu_;
  std::condition_variable cv_, idle_cv_;
  std::thread worker_;
  CityIndex idx_;
  Loader load_;
  Config cfg_;
  bool single_ = false;
  uint32_t* buf_[2] = {nullptr, nullptr};
  size_t cap_words_ = 0;
  uint64_t free_at_[2] = {0, 0};
  std::shared_ptr<const CitySnap> active_;
  std::shared_ptr<CitySnap> ready_;
  CityWant want_;
  float want_cam_[3] = {0, 0, 0};
  bool have_want_ = false;
  bool busy_ = false, has_job_ = false, stop_ = false, last_failed_ = false;
  std::vector<CityItem> job_items_;
  Job job_;
  uint64_t gen_ = 0;
  std::string last_note_;
  std::map<std::pair<uint32_t, int>, std::shared_ptr<BakeField>> cache_;  // worker only
};

}  // namespace quest_bake
