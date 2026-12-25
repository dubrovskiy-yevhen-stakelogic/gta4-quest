// The RECORD TEMPLATE of a static draw, in the SHADOW. Pure logic over a device block as bytes and a reader's draw
// list, std only: included by gta4-recomp/src/gta4_native_hooks.cpp and by quest/sr3/tests/sr3_template_tests.cpp.
//
// THE CLAIM UNDER TEST. Inside a static model command (sub_821BB6D8) the title thread spends its time in two places
// (route profile): the lean capture of each draw (QuestLeanCaptureLive: five keys built from the device block and
// looked up) and the guest's material Apply + geometry bind. Both are functions of
//   (a) the device's non-constant state before the draw's Apply            -> "parts"   (DeviceParts + the hooks'
//                                                                             Set* slots)
//   (b) what the guest's routine will write for this draw                  -> "sig"     (DrawSig, from the native
//                                                                             reader quest/rage/rage_static.h)
// If that is the whole truth, a table keyed by (context of draw j, sig_j) can hand out the capture's interned state
// (fixed, material, texture set, stream set) and the device state the guest leaves, without running the guest's
// Apply and without building a single capture key. The constants (c0..c11, ambient, the material's registers) are
// not part of this: they stay live values written per draw.
//
// The state is taken in PARTS, because a draw overwrites some of it (the texture stages it binds, stream 0, the
// index buffer, the declaration, the shaders) and must not be keyed by what was there before:
//   fixed    the fixed-state word ranges, the boolean words, the render-target slots, the phase
//   stage s  fetch constants + handle + the Set* slot of texture stage s
//   geom     stream 0, the index buffer, the declaration
//   shaders  the VS / PS slots (written per draw on the path with materials; context on the depth-only path)
//   streams  streams 1..16
// Two keys are tried side by side (one hash of everything is exact but known for only half of the draws while driving
// - it depends on which object was drawn before):
//   WIDE  context = fixed + streams + every stage the draw does NOT bind      (everything the draw does not write)
//   LEAN  context = fixed + streams                                           (the unbound stages are assumed unread)
// and under each: what the draw left (post: fixed; the bound stages + geom + shaders) and what the capture interned.
// A difference under an equal key is a hole in that key's model. Apart from the tables, every draw is checked
// directly for writes outside its own parts (an unbound stage, streams 1..16).
//
// THE SHADOW counts all this while the guest runs as always and nothing is drawn differently.
#pragma once

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>

#include "../rage/rage_static.h"
#include "sr3_fields.h"
#include "../sdc/sdc_prog.h"

namespace quest_sr3 {

// ---- hashing (std only; 8 bytes a step, two lanes) ------------------------------------------------------------------
inline uint64_t Mix(uint64_t h, uint64_t v) {
  h ^= v;
  h *= 0x9E3779B97F4A7C15ull;
  return h ^ (h >> 29);
}
inline uint64_t HashBytes(const void* data, size_t size, uint64_t seed) {
  const uint8_t* p = static_cast<const uint8_t*>(data);
  uint64_t a = seed ^ 0xD6E8FEB86659FD93ull, b = seed + size * 0xA0761D6478BD642Full;
  while (size >= 16) {
    uint64_t x, y;
    std::memcpy(&x, p, 8), std::memcpy(&y, p + 8, 8);
    a = (a ^ x) * 0x9E3779B97F4A7C15ull, a ^= a >> 31;
    b = (b ^ y) * 0xC2B2AE3D27D4EB4Full, b ^= b >> 29;
    p += 16, size -= 16;
  }
  uint64_t tail[2] = {0, 0};
  if (size) std::memcpy(tail, p, size);
  a = (a ^ tail[0]) * 0x9E3779B97F4A7C15ull, a ^= a >> 31;
  b = (b ^ tail[1]) * 0xC2B2AE3D27D4EB4Full, b ^= b >> 29;
  return Mix(a, b);
}

// ---- (a) the device's non-constant state, in parts ------------------------------------------------------------------
// The device regions the capture's keys read that are not shader constants (quest/sdc/sdc_prog.h names them). The
// hooks mix their Set* slots into the matching part afterwards (the capture reads them next to the device), and the
// render-target slots and the phase into `fixed`. NOT here: the constant banks, the dirty words.
inline constexpr uint32_t kStages = quest_sdc_prog::kStages;
inline constexpr uint32_t kDeclarationWord = 11812;  // quest_rage::off::kDevDeclaration
// The clip plane (98 % of the new LEAN keys were new only through these words). The game sets a camera-dependent
// plane for the water reflection and the device keeps it after the pass turns the plane off; with the enable mask 0
// nothing drawn can depend on it, and the capture's own fixed key already reads it as zero (quest/cpu/ucp_canon.h,
// gta4_quest_ucp_canon 1 = default: the exactness argument is there). The key does the same.
inline constexpr uint32_t kClipPlane0 = 10272, kClipControl = 10564;  // draw_state.h kClipPlane0Offset / kClipControlPackedOffset
inline constexpr uint32_t kClipEnableMask = 0x3Fu;                    // quest_ucp::kEnableMask (the word is big-endian)
inline bool ClipPlaneOff(const uint8_t* device) { return (device[kClipControl + 3] & kClipEnableMask) == 0; }
// The pieces of the LEAN key's context, one hash each, for the census "which piece made the key new" : the
// fixed-state word ranges one by one, the booleans, and what the hooks add (targets, depth-stencil, phase; the
// shaders on the depth-only path; streams 1..16).
enum CtxPart : uint32_t {
  kCtxRange0 = 0,  // + index into quest_sdc_prog::kFixedRanges
  kCtxBools = 11,
  kCtxTargets,
  kCtxDepthStencil,
  kCtxPhase,
  kCtxStreams,
  kCtxShaders,
  kCtxParts,
  kCtxTail = kCtxParts,  // the previous pass's tail / the prologue (not a device piece)
  kCtxCauses,
  kCtxNone = kCtxCauses,  // no single piece explains the new key
  kCtxCounters
};
static_assert(quest_sdc_prog::kFixedRanges.size() == 11);
inline const char* CtxName(uint32_t c) {
  static const char* const kNames[kCtxCounters] = {
      "clip0_10272", "window_10432", "blendc_10460", "stencil_10492", "ds_blend_10548", "blend13_10584",
      "smask_10752", "bias_10832",   "bctl_11844",   "dsen_11868",    "viewport_12640", "bools",
      "targets",     "depth_stencil", "phase",       "streams",       "shaders",        "tail",
      "none"};
  return c < kCtxCounters ? kNames[c] : "?";
}
struct Parts {
  uint64_t fixed = 0;
  uint64_t stage[kStages] = {};
  uint64_t geom = 0;
  uint64_t shaders = 0;
  uint64_t streams = 0;
  uint64_t part[kCtxParts] = {};  // (census only; the hooks fill kCtxTargets.. themselves)
};
inline void DeviceParts(const uint8_t* device, Parts* out) {
  namespace p = quest_sdc_prog;
  uint64_t h = 0xF1ull;
  for (size_t i = 0; i < p::kFixedRanges.size(); ++i) {
    const p::Range& r = p::kFixedRanges[i];
    static constexpr uint8_t kNoPlane[16] = {};
    const bool no_plane = r.first == kClipPlane0 && r.end - r.first == sizeof(kNoPlane) && ClipPlaneOff(device);
    out->part[kCtxRange0 + i] = HashBytes(no_plane ? kNoPlane : device + r.first, r.end - r.first, r.first);
    h = Mix(h, out->part[kCtxRange0 + i]);
  }
  uint32_t words[3];
  std::memcpy(&words[0], device + p::kBoolVs, 4), std::memcpy(&words[1], device + p::kBoolPs, 4);
  out->part[kCtxBools] = HashBytes(words, 8, 4);
  out->fixed = Mix(h, out->part[kCtxBools]);
  for (uint32_t s = 0; s < kStages; ++s) {
    uint32_t handle;
    std::memcpy(&handle, device + p::kTexHandleBase + 4 * s, 4);
    out->stage[s] = Mix(HashBytes(device + p::kFetchBase + s * p::kFetchBytes, p::kFetchBytes, 2), handle);
  }
  std::memcpy(&words[0], device + p::kStreamRow, 4), std::memcpy(&words[1], device + p::kIndexBuffer, 4);
  std::memcpy(&words[2], device + kDeclarationWord, 4);
  out->geom = HashBytes(words, 12, 3);
  out->shaders = 0x5Bull;
  out->streams = HashBytes(device + p::kStreamRow + 4, (p::kStreams - 1) * 4, 5);
  out->part[kCtxStreams] = out->streams;
}
// The stages of `mask` (bound = true) or the others, as one hash.
inline uint64_t StagesHash(const Parts& parts, uint32_t mask, bool bound) {
  uint64_t h = bound ? 0xB0ull : 0x0Bull;
  for (uint32_t s = 0; s < kStages; ++s)
    if ((((mask >> s) & 1u) != 0) == bound) h = Mix(h, parts.stage[s] + s);
  return h;
}

// ---- (b) what the guest's routine writes for one draw ---------------------------------------------------------------
// Everything of the reader's draw that reaches the device outside the constant banks: the geometry's buffers and
// declaration, the shaders, the pass (its render states), the texture binds with their sampler-state lists. The
// register VALUES are not part of it (live); the register LAYOUT follows from the pass.
inline uint64_t DrawSig(const quest_rage::DrawList& list, size_t j) {
  const quest_rage::Draw& d = list.draws[j];
  const uint32_t head[] = {uint32_t(list.path), d.decl_d3d,      d.vb_d3d, d.stride,       d.ib_d3d, d.index_count,
                           d.primitive_d3d,     d.alt_stream,    d.vs_d3d, d.ps_d3d,       d.pass,   d.state_count,
                           d.tex_count,         uint32_t(d.end_flag)};
  uint64_t h = HashBytes(head, sizeof(head), 11);
  if (d.state_count) h = Mix(h, HashBytes(list.states.data() + 2 * size_t(d.first_state), 8 * size_t(d.state_count), 12));
  for (uint32_t i = 0; i < d.tex_count; ++i) {
    const quest_rage::TexBind& t = list.textures[d.first_tex + i];
    // (an unresolved texture object keeps its own address: still an identity, never equal to a D3D handle's entry)
    const uint32_t bind[] = {uint32_t(t.ps), uint32_t(t.stage), t.texture ? (t.d3d_known ? t.d3d : t.texture) : 0u,
                             uint32_t(t.texture != 0) | (t.d3d_known ? 2u : 0u), t.sampler_states,
                             uint32_t(t.sampler_state_count)};
    h = Mix(h, HashBytes(bind, sizeof(bind), 13));
  }
  return h;
}
// The texture stages the draw binds (bit = device stage).
inline uint32_t BoundStages(const quest_rage::DrawList& list, size_t j) {
  const quest_rage::Draw& d = list.draws[j];
  uint32_t mask = 0;
  for (uint32_t i = 0; i < d.tex_count; ++i) {
    const uint32_t stage = list.textures[d.first_tex + i].stage;
    if (stage < kStages) mask |= 1u << stage;
  }
  return mask;
}
// What the guest does after draw j and before the next draw's Apply: the pass's render states go back to the
// defaults when the "end" flag is set (sub_827BAEE0). The first draw of a command has the prologue instead: the
// lighting word (render state 24) when the draw mode applies it.
inline uint64_t TailSig(const quest_rage::DrawList& list, size_t j) {
  const quest_rage::Draw& d = list.draws[j];
  return Mix(0x7A11ull, (uint64_t(d.pass) << 1) | d.end_flag);
}
inline uint64_t PrologueSig(const quest_rage::DrawList& list) {
  return Mix(0x9801ull, list.light_applies ? (uint64_t{1} << 32) | list.light_word : 0);
}

// ---- the table ------------------------------------------------------------------------------------------------------
struct Entry {
  uint64_t key = 0;       // 0 = empty
  uint32_t post_fixed = 0, post_own = 0;  // what the draw left: the fixed part; the bound stages + geom (+ shaders)
  std::array<uint16_t, kFieldCount> field{};
  uint8_t records = 0;    // lean records the draw produced
  uint8_t attempts = 0;   // captures attempted (0: a gate of the draw hook dropped the draw before the capture)
  uint16_t pad = 0;
};

class Table {
 public:
  explicit Table(uint32_t log2_slots = 18) : mask_((uint32_t{1} << log2_slots) - 1), slots_(new Entry[size_t(mask_) + 1]) {}
  // The entry of `key`, or a free slot for it (found = false). Null: the table is full (the caller clears).
  Entry* Find(uint64_t key, bool* found) {
    key |= 1;  // never 0
    for (uint32_t i = uint32_t(key >> 20) & mask_, probes = 0; probes < 64; i = (i + 1) & mask_, ++probes) {
      Entry& e = slots_[i];
      if (e.key == key) return *found = true, &e;
      if (!e.key) {
        if (used_ * 4 >= (uint64_t(mask_) + 1) * 3) return nullptr;
        return *found = false, &e;
      }
    }
    return nullptr;
  }
  void Claim(Entry* e, uint64_t key) { e->key = key | 1, ++used_; }
  void Clear() {
    for (uint64_t i = 0; i <= mask_; ++i) slots_[i] = Entry{};
    used_ = 0;
  }
  uint64_t used() const { return used_; }

 private:
  uint32_t mask_;
  uint64_t used_ = 0;
  std::unique_ptr<Entry[]> slots_;
};

// A set of 64-bit keys (the draw sigs: was this object's draw seen under ANY state?).
class KeySet {
 public:
  explicit KeySet(uint32_t log2_slots = 17) : mask_((uint32_t{1} << log2_slots) - 1), slots_(new uint64_t[size_t(mask_) + 1]()) {}
  // True when the key was already there; inserts it otherwise (a full set forgets everything first).
  bool TestAndSet(uint64_t key) {
    key |= 1;
    for (int pass = 0; pass < 2; ++pass) {
      for (uint32_t i = uint32_t(key >> 20) & mask_, probes = 0; probes < 64; i = (i + 1) & mask_, ++probes) {
        if (slots_[i] == key) return true;
        if (!slots_[i]) {
          if (used_ * 4 >= (uint64_t(mask_) + 1) * 3) break;
          slots_[i] = key, ++used_;
          return false;
        }
      }
      std::memset(slots_.get(), 0, (size_t(mask_) + 1) * 8), used_ = 0;
    }
    return false;
  }

 private:
  uint32_t mask_;
  uint64_t used_ = 0;
  std::unique_ptr<uint64_t[]> slots_;
};

// ---- counters ([path]: 0 with materials, 1 depth only; [variant]: kWide / kLean) ------------------------------------
enum Variant : uint32_t { kWide, kLean, kVariants };
inline const char* VariantName(uint32_t v) { return v == kWide ? "wide" : "lean"; }
struct KeyCounters {
  uint64_t known = 0;      // the key was in the table
  uint64_t exact = 0;      // ... and what the draw left and every template field are equal
  uint64_t fresh = 0;      // the key was not in the table: learnt
  uint64_t bad_fixed = 0;  // known: the fixed part after the draw differs
  uint64_t bad_own = 0;    // known: the bound stages / geometry / shaders after the draw differ
  uint64_t bad_skip = 0;   // known: the capture was attempted both times, a lean record came only once
  uint64_t bad_field[kFieldCount] = {};
  uint64_t commands_full = 0, draws_in_full = 0;  // commands whose draws were all known and exact
  uint64_t cleared = 0;    // the table filled up and was emptied
};
struct Counters {
  uint64_t commands[2] = {}, commands_refused = 0;  // refused: the reader gave no list (nothing was keyed)
  uint64_t draws[2] = {};
  uint64_t fresh_sig[2] = {};    // the draw's sig was never seen (a new object's draw, not a new state)
  uint64_t gated[2] = {};        // a gate of the draw hook dropped the draw before the capture
  uint64_t no_record[2] = {};    // the capture was attempted and wrote no lean record (the old path took the draw)
  uint64_t gate_flips[2] = {};   // known (lean key): gated one time and not the other (the gates are not template content)
  uint64_t wrote_rest[2] = {};   // a stage the draw does not bind changed between the previous draw and this one
  uint64_t wrote_streams[2] = {};  // streams 1..16 changed
  uint64_t wrote_shaders = 0;    // depth only: the VS / PS slots changed
  uint64_t fixed_moved[2] = {};  // the fixed part at this draw differs from the previous draw's (information)
  // The census of new LEAN keys: [piece] = the key would have been known without that piece of the context (it alone
  // was new); kCtxTail = without the previous pass's tail / the prologue; kCtxNone = no single piece explains it.
  uint64_t cause[2][kCtxCounters] = {};
  uint64_t extra = 0;            // DrawIndexedVertices calls beyond the reader's list
  uint64_t ns = 0;               // time spent reading the state (sampled)
  KeyCounters key[2][kVariants];
};

// ---- the shadow of one thread ----------------------------------------------------------------------------------------
struct Shadow {
  Table table[kVariants];
  KeySet sigs;
  KeySet loo[kCtxCauses];  // the leave-one-out keys seen so far, per piece
  Counters c;
  Tap tap;
  // the command in flight
  bool active = false;
  uint32_t path = 0, cmd_draws = 0;
  bool cmd_full[kVariants] = {};
  Parts prev;
  uint64_t prev_tail = 0;
  // the draw whose capture has not been read yet
  bool pending = false;
  struct Pending {
    Entry* entry = nullptr;
    bool known = false, post_ok = false;
  } pend[kVariants];
};

namespace detail {
inline void Finalize(Shadow& s) {
  if (!s.pending) return;
  s.pending = false;
  Counters& c = s.c;
  const uint32_t path = s.path;
  const uint8_t records = uint8_t(s.tap.v[0] > 255 ? 255 : s.tap.v[0]);
  const uint8_t attempts = uint8_t(s.tap.v[1 + kFieldCount] > 255 ? 255 : s.tap.v[1 + kFieldCount]);
  std::array<uint16_t, kFieldCount> field{};
  if (records) {
    for (uint32_t f = 0; f < kFieldCount; ++f) {
      const uint64_t v = s.tap.v[1 + f];
      field[f] = uint16_t(v ^ (v >> 16) ^ (v >> 32) ^ (v >> 48));
    }
  } else if (attempts) {
    ++c.no_record[path];
  } else {
    ++c.gated[path];
  }
  for (uint32_t v = 0; v < kVariants; ++v) {
    Shadow::Pending& p = s.pend[v];
    KeyCounters& k = c.key[path][v];
    Entry* const e = p.entry;
    if (!e) {  // (the table was full when the draw came: nothing to compare with, nothing stored)
      s.cmd_full[v] = false;
      continue;
    }
    if (!p.known) {
      e->field = field, e->records = records, e->attempts = attempts;
      s.cmd_full[v] = false;
      continue;
    }
    bool exact = p.post_ok;
    if (!e->attempts != !attempts) {
      if (v == kLean) ++c.gate_flips[path];  // (a gate's decision: the hook takes it per draw, with or without a template)
    } else if (attempts && !e->records != !records) {
      ++k.bad_skip, exact = false;
    } else if (records && e->records) {
      for (uint32_t f = 0; f < kFieldCount; ++f) {
        if (e->field[f] == field[f]) continue;
        ++k.bad_field[f];
        if (f != kTargets) exact = false;  // (targets are context: taken from the frame, never from a template)
      }
    }
    if (exact) {
      ++k.exact;
    } else {
      s.cmd_full[v] = false;
    }
    if (attempts || !e->attempts) e->field = field, e->records = records, e->attempts = attempts;  // the newest capture wins
  }
}
}  // namespace detail

// A static model command begins (before the guest's routine): `now` = the state parts of the device now.
inline void CommandBegin(Shadow& s, const quest_rage::DrawList& list, const Parts& now) {
  s.active = true;
  s.path = list.path == quest_rage::Path::kMaterial ? 0 : 1;
  s.cmd_draws = 0;
  for (bool& full : s.cmd_full) full = true;
  s.prev = now, s.prev_tail = PrologueSig(list);
  s.pending = false;
}

// DrawIndexedVertices number `j` of the command, before the capture: `now` = the state parts of the device now. The
// capture of this draw is read from the tap at the next call / CommandEnd.
inline void Draw(Shadow& s, const quest_rage::DrawList& list, size_t j, const Parts& now) {
  detail::Finalize(s);
  s.tap = Tap{};
  Counters& c = s.c;
  if (j >= list.draws.size()) {
    ++c.extra;
    for (bool& full : s.cmd_full) full = false;
    return;
  }
  const uint32_t path = s.path;
  ++c.draws[path], ++s.cmd_draws;
  const uint64_t sig = DrawSig(list, j);
  const uint32_t bound = BoundStages(list, j);
  if (!s.sigs.TestAndSet(sig)) ++c.fresh_sig[path];
  // direct checks: what the draw must not have written
  const uint64_t rest_prev = StagesHash(s.prev, bound, false);
  if (StagesHash(now, bound, false) != rest_prev) ++c.wrote_rest[path];
  if (now.streams != s.prev.streams) ++c.wrote_streams[path];
  if (path && now.shaders != s.prev.shaders) ++c.wrote_shaders;
  if (now.fixed != s.prev.fixed) ++c.fixed_moved[path];
  // the two keys
  const uint64_t common = Mix(Mix(Mix(s.prev.fixed, s.prev.streams), path ? s.prev.shaders : 0x11ull), s.prev_tail);
  const uint64_t keys[kVariants] = {Mix(Mix(common, rest_prev), sig), Mix(Mix(common, 0x1EA4ull), sig)};
  const uint32_t post_fixed = uint32_t(now.fixed ^ (now.fixed >> 32));
  const uint64_t own = Mix(Mix(StagesHash(now, bound, true), now.geom), path ? 0x11ull : now.shaders);
  const uint32_t post_own = uint32_t(own ^ (own >> 32));
  for (uint32_t v = 0; v < kVariants; ++v) {
    KeyCounters& k = c.key[path][v];
    bool found = false;
    Entry* e = s.table[v].Find(keys[v], &found);
    if (!e) {
      s.table[v].Clear(), ++k.cleared;
      e = s.table[v].Find(keys[v], &found);
    }
    Shadow::Pending& p = s.pend[v];
    p.entry = e, p.known = found, p.post_ok = false;
    if (v == kLean) {
      // The census: the context as a xor of per-piece terms, so that "without piece c" is one xor. Every draw feeds
      // the leave-one-out sets; a new key asks them which piece alone was new.
      uint64_t term[kCtxCauses], all = 0;
      for (uint32_t i = 0; i < kCtxParts; ++i) {
        term[i] = i == kCtxShaders && !path ? 0 : Mix(0xC0DEull + i, s.prev.part[i]);
        all ^= term[i];
      }
      term[kCtxTail] = Mix(0x7A17ull, s.prev_tail), all ^= term[kCtxTail];
      bool any = false;
      for (uint32_t i = 0; i < kCtxCauses; ++i) {
        if (!s.loo[i].TestAndSet(Mix(all ^ term[i], sig)) || (e && found)) continue;
        ++c.cause[path][i], any = true;
      }
      if (!(e && found) && !any) ++c.cause[path][kCtxNone];
    }
    if (e && found) {
      ++k.known;
      const bool fixed_ok = e->post_fixed == post_fixed, own_ok = e->post_own == post_own;
      if (!fixed_ok) ++k.bad_fixed;
      if (!own_ok) ++k.bad_own;
      p.post_ok = fixed_ok && own_ok;
    } else {
      ++k.fresh;
      if (e) s.table[v].Claim(e, keys[v]);
    }
    if (e) e->post_fixed = post_fixed, e->post_own = post_own;
  }
  s.pending = true;
  s.prev = now, s.prev_tail = TailSig(list, j);
}

// After the guest's routine returned.
inline void CommandEnd(Shadow& s) {
  if (!s.active) return;
  s.active = false;
  detail::Finalize(s);
  ++s.c.commands[s.path];
  for (uint32_t v = 0; v < kVariants; ++v) {
    if (!s.cmd_full[v] || !s.cmd_draws) continue;
    KeyCounters& k = s.c.key[s.path][v];
    ++k.commands_full, k.draws_in_full += s.cmd_draws;
  }
}

inline std::string Line(const Counters& c, uint64_t frames, const Shadow& s) {
  char buf[640];
  std::string out;
  const double f = frames ? double(frames) : 1.0;
  std::snprintf(buf, sizeof(buf), "sr3-shadow v3 frames=%llu refused=%llu extra=%llu ns/f=%.0f tables=%llu,%llu",
                (unsigned long long)frames, (unsigned long long)c.commands_refused, (unsigned long long)c.extra,
                double(c.ns) / f, (unsigned long long)s.table[kWide].used(), (unsigned long long)s.table[kLean].used());
  out += buf;
  for (uint32_t p = 0; p < 2; ++p) {
    std::snprintf(buf, sizeof(buf),
                  " | %s cmds=%llu draws=%llu fresh_sig=%llu gated=%llu no_record=%llu gate_flips=%llu wrote_rest=%llu "
                  "wrote_streams=%llu wrote_shaders=%llu fixed_moved=%llu",
                  p ? "depth" : "mat", (unsigned long long)c.commands[p], (unsigned long long)c.draws[p],
                  (unsigned long long)c.fresh_sig[p], (unsigned long long)c.gated[p],
                  (unsigned long long)c.no_record[p], (unsigned long long)c.gate_flips[p],
                  (unsigned long long)c.wrote_rest[p], (unsigned long long)c.wrote_streams[p],
                  (unsigned long long)(p ? c.wrote_shaders : 0), (unsigned long long)c.fixed_moved[p]);
    out += buf;
    out += " new_by:";
    for (uint32_t i = 0; i < kCtxCounters; ++i) {
      if (!c.cause[p][i]) continue;
      std::snprintf(buf, sizeof(buf), " %s=%llu", CtxName(i), (unsigned long long)c.cause[p][i]);
      out += buf;
    }
    for (uint32_t v = 0; v < kVariants; ++v) {
      const KeyCounters& k = c.key[p][v];
      std::snprintf(buf, sizeof(buf),
                    " ; %s known=%llu exact=%llu fresh=%llu full=%llu in_full=%llu cleared=%llu bad_fixed=%llu "
                    "bad_own=%llu bad_skip=%llu bad:",
                    VariantName(v), (unsigned long long)k.known, (unsigned long long)k.exact,
                    (unsigned long long)k.fresh, (unsigned long long)k.commands_full,
                    (unsigned long long)k.draws_in_full, (unsigned long long)k.cleared,
                    (unsigned long long)k.bad_fixed, (unsigned long long)k.bad_own, (unsigned long long)k.bad_skip);
      out += buf;
      for (uint32_t i = 0; i < kFieldCount; ++i) {
        std::snprintf(buf, sizeof(buf), " %s=%llu", FieldName(i), (unsigned long long)k.bad_field[i]);
        out += buf;
      }
    }
  }
  return out;
}

}  // namespace quest_sr3
