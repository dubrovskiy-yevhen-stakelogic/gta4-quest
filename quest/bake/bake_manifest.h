// BAKE pilot: the lamp manifest of a scene, accumulated over many frames from the lamps the title EMITS (the
// contribution VS constants c208..c219 that the N5 planner already decodes on the recorder thread) and, separately,
// from the producer (the guest registrar sub_822B2B50, its world-light provenance entity / model / ordinal). The host
// tool quest/tools/bake/bk_manifest.py joins both by the content key and selects a bounded static set.
//
// Content key (never a guest address: the producer's record slots are a rotating arena, its token is no generation):
// family, the light type c208.x, the world position c209.xyz quantised to 1/64 m, the RGB support radius (n5_list.h
// N5Radius: sqrt(K / c213.x)) to 1/64 m, the spot direction c210 to 1/256 (types 2 / 4 only) and the cone c217.x /
// c218.x to 1/1024. Colour / intensity (c219) are NOT in the key - recorded as min / max (they may ramp with the hour).
// The producer side keys by the same quantised position (+ type) - the join is by position, then checked for 1:1.
//
// Pure logic, no Vulkan / guest memory: host-tested by quest/bake/tests/bake_manifest_test.cpp.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

namespace quest_bake {

inline constexpr const char* kFilesDir = "/sdcard/Android/data/io.github.gta4.quest/files";

inline int32_t Q(double v, double scale) {
  const double q = std::floor(v * scale + 0.5);
  return q > 2.0e9 ? 2000000000 : (q < -2.0e9 ? -2000000000 : int32_t(q));
}
inline uint64_t Mix(uint64_t h, uint64_t v) {  // splitmix-style combine (deterministic across builds / hosts)
  h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
  h ^= h >> 31;
  h *= 0xBF58476D1CE4E5B9ull;
  h ^= h >> 27;
  return h;
}
inline double SupportK(uint8_t family) { return family == 4 ? 0.4226497308 : 0.4376586749; }
// The RGB support radius of one emitted lamp (n5_list.h N5Radius without the margin); -1 = no finite support.
inline double Radius(const float vs[12][4], uint8_t family) {
  const double inv = double(vs[5][0]);
  if (!(inv > 0.0) || !std::isfinite(inv)) return -1.0;
  const double r = std::sqrt(SupportK(family) / inv);
  return std::isfinite(r) ? r : -1.0;
}
inline bool IsSpot(float type) { return type == 2.0f || type == 4.0f; }
// The content key of an emitted lamp (contribution c208..c219 as vs[k] = c[208 + k]).
inline uint64_t LampKey(const float vs[12][4], uint8_t family) {
  uint64_t h = Mix(0x42414B45ull, family);
  h = Mix(h, uint64_t(int64_t(Q(vs[0][0], 1.0))));
  for (int i = 0; i < 3; ++i) h = Mix(h, uint64_t(int64_t(Q(vs[1][i], 64.0))));
  h = Mix(h, uint64_t(int64_t(Q(Radius(vs, family), 64.0))));
  if (IsSpot(vs[0][0])) {
    for (int i = 0; i < 3; ++i) h = Mix(h, uint64_t(int64_t(Q(vs[2][i], 256.0))));
    h = Mix(h, uint64_t(int64_t(Q(vs[9][0], 1024.0))));
    h = Mix(h, uint64_t(int64_t(Q(vs[10][0], 1024.0))));
  }
  return h;
}
// The position key (producer join): quantised position (1/64 m) + type.
inline uint64_t PosKey(const float pos[3], int type) {
  uint64_t h = Mix(0x504F53ull, uint64_t(int64_t(type)));
  for (int i = 0; i < 3; ++i) h = Mix(h, uint64_t(int64_t(Q(pos[i], 64.0))));
  return h;
}

// ---- the emitted (renderer) manifest -----------------------------------------------------------------------------------
struct LampEntry {
  uint64_t key = 0;
  uint8_t family = 0;
  float vs[12][4] = {};  // the first sighting's c208..c219
  float rgb_min[4] = {}, rgb_max[4] = {};  // c219 min / max over sightings
  uint32_t first_frame = 0, last_frame = 0, frames = 0;
  uint32_t cls[3] = {};  // FAR / NEAR / LEFT counts (n5_plan.h N5DClass order)
  uint32_t eyes = 0;     // (reserved)
  // (BAKE city) the intensity's history and the camera distance of the sightings: w_changes = sightings whose c219.w
  // differs from the previous one (a fade-in is a short run, a flicker / scripted lamp keeps changing: bk_city.py rule
  // 'flicker'); d_min / d_max = the camera's distance (c15) at the sightings, with the intensity there (a distance fade
  // shows as w_dmax < w_dmin) - only when the caller passes the camera
  float w_last = 0.0f;
  uint32_t w_changes = 0;
  float d_min = -1.0f, d_max = -1.0f, w_dmin = 0.0f, w_dmax = 0.0f;
};
class LampManifest {
 public:
  static constexpr size_t kMaxEntries = 65536;
  // (BAKE city) a lamp seen in fewer than kPruneFrames frames and not for kPruneAge frames is dropped when the table is
  // full (a moving light makes a new key per position; static lamps are seen for hundreds of frames and stay)
  static constexpr uint32_t kPruneFrames = 8, kPruneAge = 600;
  // (BAKE city) the admitted families (bit 1 << family; default all): gta4_quest_bake_manifest_fam - the city capture
  // keeps ps5 / ps6 (0x0C), the headlights (ps4) and cookies (ps14) only counted (skipped_fam)
  void SetFamilyMask(uint32_t m) { fam_mask_ = m; }
  // One emitted lamp of frame `frame`, its D class (0 FAR, 1 NEAR, 2 LEFT); cam (optional) the camera position (c15).
  // Returns false when the table is full.
  bool Add(uint32_t frame, const float vs[12][4], uint8_t family, uint8_t cls, const float* cam = nullptr) {
    if (family >= 32 || !(fam_mask_ >> family & 1u)) {
      ++skipped_fam_;
      return true;
    }
    for (int k = 0; k < 12; ++k)
      for (int i = 0; i < 4; ++i)
        if (!std::isfinite(vs[k][i])) {
          ++nonfinite_;
          return true;
        }
    const uint64_t key = LampKey(vs, family);
    auto it = map_.find(key);
    if (it == map_.end()) {
      if (map_.size() >= kMaxEntries) Prune(frame);
      if (map_.size() >= kMaxEntries) {
        ++full_;
        return false;
      }
      LampEntry e;
      e.key = key;
      e.family = family;
      std::memcpy(e.vs, vs, sizeof(e.vs));
      for (int i = 0; i < 4; ++i) e.rgb_min[i] = e.rgb_max[i] = vs[11][i];
      e.first_frame = frame;
      it = map_.emplace(key, e).first;
    }
    LampEntry& e = it->second;
    for (int i = 0; i < 4; ++i) {
      e.rgb_min[i] = std::min(e.rgb_min[i], vs[11][i]);
      e.rgb_max[i] = std::max(e.rgb_max[i], vs[11][i]);
    }
    const float w = vs[11][3];
    if (e.frames && std::fabs(w - e.w_last) > 1e-4f * std::max(1.0f, std::fabs(w))) ++e.w_changes;
    e.w_last = w;
    if (cam && std::isfinite(cam[0]) && std::isfinite(cam[1]) && std::isfinite(cam[2])) {
      const float dx = vs[1][0] - cam[0], dy = vs[1][1] - cam[1], dz = vs[1][2] - cam[2];
      const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
      if (e.d_min < 0.0f || d < e.d_min) e.d_min = d, e.w_dmin = w;
      if (e.d_max < 0.0f || d > e.d_max) e.d_max = d, e.w_dmax = w;
    }
    if (e.last_frame != frame || e.frames == 0) ++e.frames;
    e.last_frame = frame;
    if (cls < 3) ++e.cls[cls];
    ++adds_;
    return true;
  }
  // Drops the short-lived old entries (kPruneFrames / kPruneAge); at most once per kPruneAge / 4 frames.
  void Prune(uint32_t frame) {
    if (pruned_at_ && frame - pruned_at_ < kPruneAge / 4) return;
    pruned_at_ = frame ? frame : 1;
    for (auto it = map_.begin(); it != map_.end();) {
      if (it->second.frames < kPruneFrames && frame - it->second.last_frame > kPruneAge) {
        it = map_.erase(it);
        ++pruned_;
      } else {
        ++it;
      }
    }
  }
  size_t size() const { return map_.size(); }
  uint64_t adds() const { return adds_; }
  uint64_t pruned() const { return pruned_; }
  // The file text: a header, then one line per entry (bk_manifest.py parses it; floats as %.9g, round-trip exact).
  std::string Text(const char* tag) const {
    std::vector<const LampEntry*> v;
    v.reserve(map_.size());
    for (const auto& kv : map_) v.push_back(&kv.second);
    std::sort(v.begin(), v.end(), [](const LampEntry* a, const LampEntry* b) { return a->key < b->key; });
    std::string s;
    char b[512];
    std::snprintf(b, sizeof(b),
                  "# bake lamps v1 %s entries=%zu adds=%llu full=%llu nonfinite=%llu pruned=%llu skipped_fam=%llu "
                  "fam_mask=%x\n",
                  tag, map_.size(), (unsigned long long)adds_, (unsigned long long)full_, (unsigned long long)nonfinite_,
                  (unsigned long long)pruned_, (unsigned long long)skipped_fam_, fam_mask_);
    s += b;
    for (const LampEntry* e : v) {
      std::snprintf(b, sizeof(b), "L %016llx fam=%u frames=%u first=%u last=%u far=%u near=%u left=%u r=%.9g c=",
                    (unsigned long long)e->key, e->family, e->frames, e->first_frame, e->last_frame, e->cls[0],
                    e->cls[1], e->cls[2], Radius(e->vs, e->family));
      s += b;
      for (int k = 0; k < 12; ++k)
        for (int i = 0; i < 4; ++i) {
          std::snprintf(b, sizeof(b), "%s%.9g", (k | i) ? "," : "", e->vs[k][i]);
          s += b;
        }
      std::snprintf(b, sizeof(b),
                    " rgbmin=%.9g,%.9g,%.9g,%.9g rgbmax=%.9g,%.9g,%.9g,%.9g wchg=%u wlast=%.9g d=%.3f,%.3f "
                    "wd=%.9g,%.9g\n",
                    e->rgb_min[0], e->rgb_min[1], e->rgb_min[2], e->rgb_min[3], e->rgb_max[0], e->rgb_max[1],
                    e->rgb_max[2], e->rgb_max[3], e->w_changes, e->w_last, e->d_min, e->d_max, e->w_dmin, e->w_dmax);
      s += b;
    }
    return s;
  }

 private:
  std::unordered_map<uint64_t, LampEntry> map_;
  uint64_t adds_ = 0, full_ = 0, nonfinite_ = 0, pruned_ = 0, skipped_fam_ = 0;
  uint32_t fam_mask_ = 0xFFFFFFFFu, pruned_at_ = 0;
};

// ---- the producer (guest registrar) table ------------------------------------------------------------------------------
struct ProducerEntry {
  uint64_t key = 0;
  float pos[3] = {}, dir[3] = {}, rgb[3] = {};
  float intensity = 0.0f, f2 = 0.0f, f3 = 0.0f, f4 = 0.0f;
  uint32_t type = 0, flags = 0;
  bool world_known = false;  // the sub_82208408 2dfx producer chain (caller 0x822089C4) was on the stack
  uint32_t caller = 0, model = 0, ordinal = 0, entity = 0, attribute_flags = 0;
  uint32_t calls = 0, entity_changes = 0, model_conflicts = 0;
  uint32_t first_frame = 0, last_frame = 0;
};
class ProducerTable {
 public:
  static constexpr size_t kMaxEntries = 65536;
  // (BK2: the table filled at 65536 - moving (world=0) producers add a key per position - and refused 4452 late adds;
  // every world producer had been seen long before.) A world-provenance producer is still admitted past the cap, up to
  // kWorldExtra more: the static candidates are never the ones dropped
  // (BAKE city: a capture along a whole route meets far more world lights than one pose) 65536 more
  static constexpr size_t kWorldExtra = 65536;
  // (BAKE city) a full table first drops the non-world entries not called for kPruneAge frames (the moving lights'
  // positions), at most once per kPruneAge / 4 frames
  static constexpr uint32_t kPruneAge = 600;
  void Prune(uint32_t frame) {
    if (pruned_at_ && frame - pruned_at_ < kPruneAge / 4) return;
    pruned_at_ = frame ? frame : 1;
    for (auto it = map_.begin(); it != map_.end();) {
      if (!it->second.world_known && frame - it->second.last_frame > kPruneAge) {
        it = map_.erase(it);
        ++pruned_;
      } else {
        ++it;
      }
    }
  }
  bool Add(uint32_t frame, const ProducerEntry& in) {
    for (int i = 0; i < 3; ++i)
      if (!std::isfinite(in.pos[i])) return true;
    const uint64_t key = PosKey(in.pos, int(in.type));
    auto it = map_.find(key);
    if (it == map_.end()) {
      if (map_.size() >= kMaxEntries) Prune(frame);
      if (map_.size() >= kMaxEntries && !(in.world_known && map_.size() < kMaxEntries + kWorldExtra)) {
        ++full_;
        return false;
      }
      ProducerEntry e = in;
      e.key = key;
      e.calls = 0;
      e.first_frame = frame;
      it = map_.emplace(key, e).first;
    }
    ProducerEntry& e = it->second;
    if (e.calls) {
      if (in.world_known && e.world_known && (in.model != e.model || in.ordinal != e.ordinal)) ++e.model_conflicts;
      if (in.entity != e.entity) ++e.entity_changes;
      if (in.world_known && !e.world_known) {  // keep the provenance once seen
        e.world_known = true;
        e.caller = in.caller;
        e.model = in.model;
        e.ordinal = in.ordinal;
        e.attribute_flags = in.attribute_flags;
      }
      e.entity = in.entity;
      std::memcpy(e.rgb, in.rgb, sizeof(e.rgb));
      e.intensity = in.intensity;
    }
    ++e.calls;
    e.last_frame = frame;
    return true;
  }
  size_t size() const { return map_.size(); }
  std::string Text(const char* tag) const {
    std::vector<const ProducerEntry*> v;
    v.reserve(map_.size());
    for (const auto& kv : map_) v.push_back(&kv.second);
    std::sort(v.begin(), v.end(), [](const ProducerEntry* a, const ProducerEntry* b) { return a->key < b->key; });
    std::string s;
    char b[640];
    std::snprintf(b, sizeof(b), "# bake producer v1 %s entries=%zu full=%llu pruned=%llu\n", tag, map_.size(),
                  (unsigned long long)full_, (unsigned long long)pruned_);
    s += b;
    for (const ProducerEntry* e : v) {
      std::snprintf(b, sizeof(b),
                    "P %016llx type=%u flags=%08x world=%d caller=%08x model=%08x ordinal=%u attr=%08x calls=%u "
                    "first=%u last=%u entity_changes=%u model_conflicts=%u pos=%.9g,%.9g,%.9g dir=%.9g,%.9g,%.9g "
                    "rgb=%.9g,%.9g,%.9g i=%.9g f2=%.9g f3=%.9g f4=%.9g\n",
                    (unsigned long long)e->key, e->type, e->flags, e->world_known ? 1 : 0, e->caller, e->model,
                    e->ordinal, e->attribute_flags, e->calls, e->first_frame, e->last_frame, e->entity_changes,
                    e->model_conflicts, e->pos[0], e->pos[1], e->pos[2], e->dir[0], e->dir[1], e->dir[2], e->rgb[0],
                    e->rgb[1], e->rgb[2], e->intensity, e->f2, e->f3, e->f4);
      s += b;
    }
    return s;
  }

 private:
  std::unordered_map<uint64_t, ProducerEntry> map_;
  uint64_t full_ = 0, pruned_ = 0;
  uint32_t pruned_at_ = 0;
};

// Atomic file write: <path>.tmp then rename (a reader never sees a half file). Returns false on any I/O error.
inline bool WriteFileAtomic(const std::string& path, const std::string& text) {
  const std::string tmp = path + ".tmp";
  FILE* f = std::fopen(tmp.c_str(), "wb");
  if (!f) return false;
  const bool ok = std::fwrite(text.data(), 1, text.size(), f) == text.size();
  if (std::fclose(f) != 0 || !ok) return false;
  return std::rename(tmp.c_str(), path.c_str()) == 0;
}

}  // namespace quest_bake
