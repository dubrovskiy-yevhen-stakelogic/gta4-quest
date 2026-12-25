// HEAD SHADOW: the player's head collapsed ONLY in the eye draws; the sun shadow, the reflections and the mirror get
// the whole head. RDR1 VR does this ( native/src/vr/VrBody.h:2053-2120 HEAD SHADOW, matrixSetHook): hook C runs the
// original matrix-set build for the player, captures the collapsed head rows into a slot ring keyed by the set and
// leaves the set the engine keeps UNCOLLAPSED; the eye scopes (BodyDrawFilter) bind a copy with the captured rows
// (headFill). Pure logic, no guest memory (byte spans in guest order): host-tested in
// quest/vr/tests/vr_head_shadow_tests.cpp; the glue is gta4_vr_head_hide.cpp.
//
// GTA IV mapping (read from the generated code, G71 = gta4_recomp.71.cpp, G70 = .70.cpp):
//  - the skin upload of a skinned geometry is sub_828E57B0(geometry r3, set r4) (G71:75203-75330): for i < u16(geom+62)
//    it copies the set entry u16(*(geom+56) + 2 i) (48 bytes at set + 32 + 48 b, G71: lhzx / mulli 48 / sub_82A00DC0 = memcpy
//    48) to a stack buffer, then sub_828BFE48(64, buffer, 3 * count) (= SetVertexShaderConstantF c64.., sub_82A42168), then
//    the geometry's Draw (vtable + 8). The renderer captures the device constants at that draw (gta4_native_hooks.cpp
//    device + 0x780), so the rows patched into THIS buffer are what that one draw skins with - thread-local, the set itself
//    is never written by the render side (RDR1 binds a copy too).
//  - the pass is the executing draw list's retail phase (gta4::gpu_pass::quest_phase, gta4_gpu_pass_context.h, decoded at
//    sub_821BB2D0): 21 warp-shadow (the sun cascades), 17 water / 19 environment / 20 interior / 36 mirror reflection keep
//    the head WHOLE by default (RDR1: "sun / character shadow, cube shadows, water reflection: the head is back"); every
//    other phase (31 scene-to-gbuffer, 15 draw-scene, and an unknown one) is an eye phase: collapsed (fail toward hiding).
//  - bone-attached rigid models read a bone through sub_828CAF58(set, out, bone) (G71:4269): out = the entry's rows
//    transposed + (set + 16) on the translation. In an eye phase the same transform is rebuilt from the captured rows.
// GTA IV adaptation (NOT RDR1): RDR1's skeleton is never collapsed; ours is (the HideHead after sub_828D5060 keeps hats
// / glasses through sub_821BFB10 and head effects hidden, gta4_vr_head_hide_logic.h OldPathCollapses). So hook C
// RE-EXPANDS the bones HideHead collapsed (only those still holding exactly the bytes HideHead wrote: a late writer's
// whole head stays as it wrote it) for the one original build, then collapses them back (the same bytes): the set is
// whole, the skeleton everybody else reads is unchanged. A refused verdict re-runs the original on the collapsed
// skeleton (= the OLD path's set).
// Fallback (RDR1 headFill): a slot found for the set but its rows no longer the captured ones (hash) is a miss; misses > 30
// and > 10 % of the hits -> HEAD SHADOW off until the next menu / property change (hook C collapses the set in place again,
// the MATRIX SET path). every build of a set address that does not publish (an NPC on a recycled pool address, the
// player refused / stale) first drops that address from the ring (Ring::Forget), so a miss is only a real late write.
// Device facts: on foot in the sun the player's set is uploaded ~2x per eye upload in p21 (whole 6016-6240 per 5 s,
// misses 0); in a vehicle the player is never drawn in p21 (0 in 3 min of a sunlit ghost drive, sun-shadowed poles in
// G180) - the game does not cast the in-car ped into the sun shadow; at night (sun z < gta4_quest_shadow_night_sun_z)
// the M9 range cut culls every sun caster. The census line "skin all pN" (every skinned upload per phase, any set)
// proves the decode sees p21 there.
#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace gta4_vr_head_shadow {

constexpr int kMaxRows = 64;           // RDR1 maxCollapse (= gta4_vr_head_hide::kMaxCollapse)
constexpr uint32_t kRowBytes = 48;     // one set entry: three float4 rows
constexpr uint32_t kBoneBytes = 64;    // one skeleton global (four float4 rows)
constexpr uint32_t kSkinRegister = 64; // sub_828E57B0: li r3,64
constexpr uint32_t kSkinUploadLr = 0x828E5858u;  // the return address of sub_828E57B0's call to sub_828BFE48

// ---- phases ----
constexpr uint64_t Bit(uint32_t p) { return p < 64 ? (uint64_t(1) << p) : 0; }
constexpr uint64_t kDefaultWholeMask = Bit(17) | Bit(19) | Bit(20) | Bit(21) | Bit(36);
// "17 19 20 21 36" (space / comma separated retail ids 0..63) or "none" (= every phase collapsed: the MATRIX SET look);
// empty / malformed -> fallback.
inline uint64_t ParsePhases(const char* text, uint64_t fallback) {
  if (!text || !*text) return fallback;
  if (std::strcmp(text, "none") == 0) return 0;
  uint64_t m = 0;
  const char* p = text;
  int n = 0;
  while (*p) {
    if (*p == ' ' || *p == ',') {
      ++p;
      continue;
    }
    char* end = nullptr;
    const long v = std::strtol(p, &end, 10);
    if (end == p || v < 0 || v > 63) return fallback;
    m |= Bit(uint32_t(v));
    ++n;
    p = end;
  }
  return n ? m : fallback;
}
// An eye phase draws the head collapsed. UINT32_MAX (not executing a decoded list) counts as an eye phase.
inline bool EyePhase(uint32_t phase, uint64_t whole_mask) { return !(phase < 64 && ((whole_mask >> phase) & 1u)); }

// ---- the identity of the captured rows (FNV-1a 64 over the set's offset float4 at set + 16 and the range's rows) ----
inline uint64_t Fnv(const uint8_t* p, size_t n, uint64_t h = 0xcbf29ce484222325ull) {
  for (size_t i = 0; i < n; ++i) {
    h ^= p[i];
    h *= 0x100000001b3ull;
  }
  return h;
}
// set16 = the 16 bytes at set + 16, rows = the entries [first, end) as in the set (48 bytes each).
inline uint64_t RowsHash(const uint8_t* set16, const uint8_t* rows, uint32_t n_rows) {
  return Fnv(rows, size_t(n_rows) * kRowBytes, Fnv(set16, 16));
}

// ---- the slot ring (RDR1 HeadSlot / publishHeadSlot / findHeadSlot: one writer, any reader, seqlock) ----
struct View {
  uint32_t first = 0, end = 0;
  uint64_t whole_hash = 0;
  uint8_t rows[kMaxRows * kRowBytes];  // the collapsed entries [first, end), guest byte order
};
struct Slot {
  std::atomic<uint64_t> seq{0};
  std::atomic<uint32_t> set{0};
  uint32_t first = 0, end = 0;
  uint64_t whole_hash = 0;
  uint8_t rows[kMaxRows * kRowBytes];
};
class Ring {
 public:
  // Single writer (the thread that runs hook C). rows = the collapsed entries [first, end).
  void Publish(uint32_t set, uint32_t first, uint32_t end, uint64_t whole_hash, const uint8_t* rows) {
    if (!set || end <= first || end - first > uint32_t(kMaxRows)) return;
    Slot& s = slots_[next_.load(std::memory_order_relaxed) % slots_.size()];
    const uint64_t q = s.seq.load(std::memory_order_relaxed);
    s.seq.store(q + 1, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_release);
    s.set.store(set, std::memory_order_relaxed);
    s.first = first;
    s.end = end;
    s.whole_hash = whole_hash;
    std::memcpy(s.rows, rows, size_t(end - first) * kRowBytes);
    s.seq.store(q + 2, std::memory_order_release);
    next_.fetch_add(1, std::memory_order_release);
  }
  // Any thread: the newest consistent slot of `set` (false: none / torn three times).
  bool Find(uint32_t set, View& out) const {
    if (!set) return false;
    const unsigned next = next_.load(std::memory_order_acquire);
    for (unsigned k = 0; k < slots_.size(); ++k) {
      const Slot& s = slots_[(next + unsigned(slots_.size()) - 1u - k) % slots_.size()];
      for (int attempt = 0; attempt < 3; ++attempt) {
        const uint64_t q0 = s.seq.load(std::memory_order_acquire);
        if (q0 & 1u) continue;
        if (s.set.load(std::memory_order_relaxed) != set) break;
        out.first = s.first;
        out.end = s.end;
        out.whole_hash = s.whole_hash;
        const bool sane = out.end > out.first && out.end - out.first <= uint32_t(kMaxRows);
        if (sane) std::memcpy(out.rows, s.rows, size_t(out.end - out.first) * kRowBytes);
        std::atomic_thread_fence(std::memory_order_acquire);
        // A Forget (any thread, no seq bump) during the copy is seen here too.
        if (s.seq.load(std::memory_order_relaxed) == q0 && s.set.load(std::memory_order_relaxed) == set) return sane;
      }
    }
    return false;
  }
  // (device: G 749 / F+ 1065 false misses): any thread that is about to (re)build the matrix set at `set` drops every
  // slot of that address - its captured rows describe a set that is being overwritten. A slot then only ever stands for
  // the player's CURRENT captured build: an NPC set later built at a recycled pool address, or the player's own set
  // rebuilt without a capture (HEAD SHOW / KNOCK-DOWN view shows the head = refused verdict), is no longer a hash
  // "miss" (both fed the RDR1 fallback rule and could trip it early in a session). CAS on the address
  // only: the single Publish writer overwrites a slot with a different address or after the CAS (both fine); a reader
  // re-checks the address after its copy. Returns the number of slots dropped.
  int Forget(uint32_t set) {
    if (!set) return 0;
    int n = 0;
    for (Slot& s : slots_) {
      uint32_t want = set;
      if (s.set.load(std::memory_order_relaxed) == set &&
          s.set.compare_exchange_strong(want, 0u, std::memory_order_acq_rel, std::memory_order_relaxed))
        ++n;
    }
    return n;
  }
  // Cheap pre-test for the hot render hooks: is `set` one of the published sets at all (no copy).
  bool Has(uint32_t set) const {
    if (!set) return false;
    for (const Slot& s : slots_)
      if (s.set.load(std::memory_order_relaxed) == set) return true;
    return false;
  }

 private:
  std::array<Slot, 8> slots_{};
  std::atomic<unsigned> next_{0};
};

// ---- the eye draw's skin upload (sub_828E57B0's stack buffer, before sub_828BFE48 copies it into c64..) ----
inline uint16_t LoadBE16(const uint8_t* p) { return uint16_t((uint32_t(p[0]) << 8) | p[1]); }
// buf = count entries of 48 bytes, remap = count big-endian u16 set indices (*(geom + 56)). Entries whose set index is in
// [v.first, v.end) get the captured collapsed rows. Returns the number of entries patched.
inline int PatchSkinUpload(uint8_t* buf, uint32_t count, const uint8_t* remap, const View& v) {
  int n = 0;
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t b = LoadBE16(remap + 2 * i);
    if (b < v.first || b >= v.end) continue;
    std::memcpy(buf + kRowBytes * i, v.rows + kRowBytes * (b - v.first), kRowBytes);
    ++n;
  }
  return n;
}

// ---- sub_828CAF58 (bone-attached models): out (4x4 float, guest order) from a 48-byte entry + the set's offset ----
inline float LoadBEF(const uint8_t* p) {
  const uint32_t v = (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
  float f;
  std::memcpy(&f, &v, 4);
  return f;
}
inline void StoreBEF(uint8_t* p, float f) {
  uint32_t v;
  std::memcpy(&v, &f, 4);
  p[0] = uint8_t(v >> 24);
  p[1] = uint8_t(v >> 16);
  p[2] = uint8_t(v >> 8);
  p[3] = uint8_t(v);
}
// G71:4269-4304: out[r][c] = entry[4 c + r] for r, c < 3; out[3][c] = entry[4 c + 3] + offset[c] (fadds, single
// precision); out[*][3] untouched.
inline void AttachmentFromEntry(const uint8_t entry[kRowBytes], const uint8_t offset[12], uint8_t out[64]) {
  for (int r = 0; r < 3; ++r)
    for (int c = 0; c < 3; ++c) std::memcpy(out + 16 * r + 4 * c, entry + 16 * c + 4 * r, 4);
  for (int c = 0; c < 3; ++c) StoreBEF(out + 48 + 4 * c, LoadBEF(entry + 16 * c + 12) + LoadBEF(offset + 4 * c));
}

// ---- Is the set the build just made WHOLE at the head? (diagnostic only, the picture is not changed) ----
// On the device (on foot at noon) every captured build had re-expanded bones 0 (in the car ~27 of 28) - the bones held
// other bytes than HideHead wrote, so a game writer after sub_828D5060 rewrote the neck subtree (on foot only). Whole
// or still collapsed? The entry's axis scale answers it at the source: an entry is (a_r, b_r, c_r, d_r - o_r) per row r
// (G71:4424 sub_828CB038), its 3x3 part = the bone's world axes (skin builds: times the rigid bind inverse): length ~1
// whole, ~1e-3 after HideHead / CollapseEntry (axes times eps).
inline float EntryAxisScale(const uint8_t entry[kRowBytes]) {
  float m = 0.0f;
  for (int c = 0; c < 3; ++c) {
    float s = 0.0f;
    for (int r = 0; r < 3; ++r) {
      const float v = LoadBEF(entry + 16 * r + 4 * c);
      s += v * v;
    }
    if (!(s == s)) return -1.0f;  // NaN: odd
    if (s > m) m = s;
  }
  return __builtin_sqrtf(m);
}
constexpr float kWholeAxis = 0.5f;       // whole bones: 1 (+- animation scale)
constexpr float kCollapsedAxis = 0.05f;  // collapsed: 1e-3 (1e-6 if collapsed twice)
enum BuiltHead { kBuiltWhole = 0, kBuiltCollapsed = 1, kBuiltOdd = 2 };
// neck / head = the set entries of the range's first bone and of the head bone (head null: not in the range).
inline BuiltHead ClassifyBuiltHead(const uint8_t* neck, const uint8_t* head) {
  const float n = EntryAxisScale(neck), h = head ? EntryAxisScale(head) : 1.0f;
  if ((n >= 0.0f && n < kCollapsedAxis) || (h >= 0.0f && h < kCollapsedAxis)) return kBuiltCollapsed;
  if (n > kWholeAxis && h > kWholeAxis) return kBuiltWhole;
  return kBuiltOdd;
}
// The entries [0, n) (n <= 64) with collapsed-small axes: bit i = entry i (e.g. the eyes the sub_82225208 hook rescales
// after a late whole rewrite; a bone whose bytes no longer matched HideHead's and that stayed collapsed).
inline uint64_t SmallAxisMask(const uint8_t* entries, uint32_t n) {
  uint64_t m = 0;
  for (uint32_t i = 0; i < n && i < 64; ++i) {
    const float s = EntryAxisScale(entries + kRowBytes * i);
    if (s >= 0.0f && s < kCollapsedAxis) m |= uint64_t(1) << i;
  }
  return m;
}

// ---- the skeleton bytes HideHead collapsed (its range [first, end), whole before and collapsed after) ----
struct Saved {
  uint32_t globals = 0, skeleton = 0;
  int first = -1, end = -1;
  uint64_t serial = 0;
  uint8_t whole[kMaxRows * kBoneBytes];
  uint8_t collapsed[kMaxRows * kBoneBytes];
  bool valid() const { return globals && first >= 0 && end > first && end - first <= kMaxRows; }
};
// Re-expand: every bone of the saved range whose current bytes are exactly HideHead's collapsed bytes gets the whole bytes
// back (restored[i - first] = true). bones = the skeleton globals (guest order). Returns the count.
inline int Uncollapse(uint8_t* bones, const Saved& s, bool* restored) {
  int n = 0;
  for (int i = s.first; i < s.end; ++i) {
    uint8_t* m = bones + kBoneBytes * uint32_t(i);
    const uint8_t* c = s.collapsed + kBoneBytes * uint32_t(i - s.first);
    const uint8_t* w = s.whole + kBoneBytes * uint32_t(i - s.first);
    restored[i - s.first] = false;
    if (std::memcmp(m, c, kBoneBytes) != 0 || std::memcmp(c, w, kBoneBytes) == 0) continue;  // late writer / not collapsed
    std::memcpy(m, w, kBoneBytes);
    restored[i - s.first] = true;
    ++n;
  }
  return n;
}
// Collapse back exactly the bones Uncollapse restored.
inline void Recollapse(uint8_t* bones, const Saved& s, const bool* restored) {
  for (int i = s.first; i < s.end; ++i)
    if (restored[i - s.first])
      std::memcpy(bones + kBoneBytes * uint32_t(i), s.collapsed + kBoneBytes * uint32_t(i - s.first), kBoneBytes);
}

// ---- re-expansion that survives a late writer that keeps the head collapsed ----
// On the device (on foot at noon) all captured sets built with the head COLLAPSED (every bone of [16, 44) small, mask
// fffffff) while re-expanded 0 / no re-expand 0: between HideHead and the build a game writer rewrote every head bone
// FROM the collapsed state (an in-place transform of the globals, or children recomputed from a collapsed parent, G = L
// * G_parent as sub_828D5D90 G71:33436): still collapsed, other bytes, so the byte match never fired and the sun shadow
// drew Niko headless on foot (the car: no such writer, exact match, whole 9357 / 9357). HideHead's collapse is a
// uniform scaling by eps = 1e-3 about the neck P (axes * eps; d -> P + (d - P) * eps, gta4_vr_ik.cpp HideHead). Any
// rigid motion D the writer applies on top commutes with it up to the moved pivot D(P): D S W = S' D W with S' the same
// scaling about D(P). So the whole bone the engine would hold is the current one with the scaling undone: axes / eps
// (exact: they carry no offset), and the position NOT as P' + (d' - P') / eps (world floats near 1000 m hold d' - P' ~
// 3e-4 m to ~6e-5 m, x 1000 = cm errors) but rebuilt down the hierarchy from the saved whole pose of this update: the
// bone's offset t in its parent's frame (t = (d_i - d_p) * A_p^-1, bone lengths do not change) placed in the parent's
// re-expanded frame, d_i' = t * A_p' + d_p' (rows a, b, c = axes, d = position, row-vector convention as sub_828D5D90).
// The range's first bone (the neck) is its own pivot: its position stays.
struct Bone34 {
  float r[4][3];  // rows a, b, c (axes), d (position); the w lanes are never touched
};
inline Bone34 LoadBone(const uint8_t* m) {
  Bone34 b;
  for (int i = 0; i < 4; ++i)
    for (int k = 0; k < 3; ++k) b.r[i][k] = LoadBEF(m + 16 * i + 4 * k);
  return b;
}
inline void StoreBone(uint8_t* m, const Bone34& b) {
  for (int i = 0; i < 4; ++i)
    for (int k = 0; k < 3; ++k) StoreBEF(m + 16 * i + 4 * k, b.r[i][k]);
}
// The longest axis row (-1: NaN).
inline float BoneAxisLen(const Bone34& b) {
  float m = 0.0f;
  for (int i = 0; i < 3; ++i) {
    const float s = b.r[i][0] * b.r[i][0] + b.r[i][1] * b.r[i][1] + b.r[i][2] * b.r[i][2];
    if (!(s == s)) return -1.0f;
    if (s > m) m = s;
  }
  return __builtin_sqrtf(m);
}
// t with p - d = t0 a + t1 b + t2 c (Cramer; false: singular / not finite).
inline bool LocalOffset(const Bone34& par, const float p[3], float t[3]) {
  const float(&a)[3] = par.r[0];
  const float(&b)[3] = par.r[1];
  const float(&c)[3] = par.r[2];
  const float v[3] = {p[0] - par.r[3][0], p[1] - par.r[3][1], p[2] - par.r[3][2]};
  // v = t * M, M rows a, b, c: columns k give v_k = t0 a_k + t1 b_k + t2 c_k
  const auto det3 = [](const float x[3], const float y[3], const float z[3]) {  // det of the rows x, y, z
    return x[0] * (y[1] * z[2] - y[2] * z[1]) - x[1] * (y[0] * z[2] - y[2] * z[0]) + x[2] * (y[0] * z[1] - y[1] * z[0]);
  };
  const float d = det3(a, b, c);
  if (!(d == d) || __builtin_fabsf(d) < 1e-6f) return false;
  t[0] = det3(v, b, c) / d;
  t[1] = det3(a, v, c) / d;
  t[2] = det3(a, b, v) / d;
  return t[0] == t[0] && t[1] == t[1] && t[2] == t[2];
}
constexpr float kHideEpsInv = 1000.0f;  // 1 / HideHead's kEps (1e-3f)
// Re-expand [s.first, s.end) in `bones` (the globals, guest order) for one matrix-set build. parents[i - first] = the
// absolute parent index of bone i (nullptr / out of [first, i) for i > first: placed under the range's first bone).
// Per bone, in index order (parents first in a RAGE skeleton):
//  - exactly HideHead's collapsed bytes -> its saved whole bytes (bit-exact, the earlier path);
//  - already whole (a late writer rebuilt it whole, or HideHead's 0.4 m filter left it) or NaN / zero -> as it is;
//  - collapsed-small axes with other bytes (late writer on top of the collapse) -> axes * 1000^n (n = 1..3 until the
//    longest axis is >= 0.0316 = 10^-1.5), position rebuilt from the saved whole offset under the re-expanded parent.
// backup[k] = the bone's bytes before (PutBack writes them back after the build), restored[k] = changed; *late = the
// bones rebuilt by detection. Returns the bones changed.
inline int Reexpand(uint8_t* bones, const Saved& s, const int* parents, uint8_t* backup, bool* restored, int* late) {
  int n = 0, nl = 0;
  for (int i = s.first; i < s.end; ++i) {
    const int k = i - s.first;
    uint8_t* m = bones + kBoneBytes * uint32_t(i);
    const uint8_t* c = s.collapsed + kBoneBytes * uint32_t(k);
    const uint8_t* w = s.whole + kBoneBytes * uint32_t(k);
    restored[k] = false;
    if (std::memcmp(m, c, kBoneBytes) == 0) {
      if (std::memcmp(c, w, kBoneBytes) == 0) continue;  // never collapsed (0.4 m filter)
      std::memcpy(backup + kBoneBytes * uint32_t(k), m, kBoneBytes);
      std::memcpy(m, w, kBoneBytes);
      restored[k] = true;
      ++n;
      continue;
    }
    Bone34 now = LoadBone(m);
    const float len = BoneAxisLen(now);
    if (!(len > 0.0f) || !(len < kCollapsedAxis)) continue;  // whole / NaN / zero: as it is
    float f = 1.0f;
    for (int e = 0; e < 3 && len * f < 0.0316f; ++e) f *= kHideEpsInv;
    if (len * f < 0.0316f) continue;
    for (int a = 0; a < 3; ++a)
      for (int q = 0; q < 3; ++q) now.r[a][q] *= f;
    if (i != s.first) {
      int p = parents ? parents[k] : -2;
      if (p < s.first || p >= i) p = s.first;
      const Bone34 wp = LoadBone(s.whole + kBoneBytes * uint32_t(p - s.first));
      const Bone34 wi = LoadBone(w);
      const Bone34 np = LoadBone(bones + kBoneBytes * uint32_t(p));  // the parent as re-expanded above
      float t[3];
      if (!LocalOffset(wp, wi.r[3], t)) continue;
      for (int q = 0; q < 3; ++q) now.r[3][q] = t[0] * np.r[0][q] + t[1] * np.r[1][q] + t[2] * np.r[2][q] + np.r[3][q];
    }  // the neck: its own pivot, the position stays where the writer put it
    std::memcpy(backup + kBoneBytes * uint32_t(k), m, kBoneBytes);
    StoreBone(m, now);
    restored[k] = true;
    ++n;
    ++nl;
  }
  if (late) *late = nl;
  return n;
}
// After the build: every bone Reexpand changed gets its previous bytes back (the skeleton everybody else reads is
// byte-identical to before the build, collapsed as HideHead / the late writer left it).
inline void PutBack(uint8_t* bones, const Saved& s, const uint8_t* backup, const bool* restored) {
  for (int i = s.first; i < s.end; ++i)
    if (restored[i - s.first])
      std::memcpy(bones + kBoneBytes * uint32_t(i), backup + kBoneBytes * uint32_t(i - s.first), kBoneBytes);
}

// ---- switches ----
// debug.gta4.head_shadow "0" / "1" overrides the menu key head_shadow; live only on the MATRIX SET path and not after a
// fallback.
inline int EffectiveShadow(int menu_value, const char* prop) {
  if (prop && (prop[0] == '0' || prop[0] == '1') && prop[1] == 0) return prop[0] - '0';
  return menu_value == 1 ? 1 : 0;
}
inline bool ShadowLive(int path, int shadow, bool fallen_back) { return path == 1 && shadow == 1 && !fallen_back; }
// RDR1 headFill: misses > 30 and > 10 % of the hits.
inline bool FallBack(uint64_t hits, uint64_t misses) { return misses > 30 && misses * 10 > hits; }

}  // namespace gta4_vr_head_shadow
