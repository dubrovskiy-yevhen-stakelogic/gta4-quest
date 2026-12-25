// TREE1 (Quest 3S): two-sided tree foliage as ONE draw, light form.
// Std only: graphics_system.cpp (the recorder's decision), quest/xr/quest_menu.cpp (the row's key), host tests
// (quest/tree1/tests/tree1_tests.cpp).
//
// What the game does. The G pass draws a two-sided leaf block twice in a row: raw cull 6 (BACK, front CW), then raw
// cull 2 (BACK, front CCW) -- the same block / index range / instance, the same banks. Each non-degenerate triangle is
// rasterized in exactly one of the two draws (the one whose front face it shows). The lever replaces such an ADJACENT
// 6 -> 2 pair by ONE draw with a private cull-NONE pipeline (cx409::Clone / Private, graphics_system.cpp): the vertex
// work and the per-draw overhead of the second side go away. The reverse order 2 -> 6 is never paired (its matrices
// differed in 50 of 50 pairs).
//
// Where. On the recorder side, before anything reaches the stereo tape: the cull-6 side is HELD by the stereo layer
// (quest_stereo::Tree1Hold instead of vkCmdDrawIndexed; every later hook / API of the recording thread emits it first,
// exactly where the renderer would have drawn it). When the very next native is the cull-2 twin (Match below) and the
// layer still holds the draw (Tree1Take: no command of this thread was recorded since), the renderer records "bind the
// private pipeline + draw" once instead of the twin: the right eye replays the merged draw from the tape like any other
// draw -- no patch of a recorded tape, no published chunk revisited (the 3S profile's tail patch had to).
//
// Exactness (why one cull-NONE draw gives the pair's bytes; the conditions are checked where noted).
//  * Coverage: same triangles, same vertex shader inputs (same block / range / instance / banks: Match), so every
//    fragment of the merged draw is a fragment of exactly one of the two original draws, with the same position, depth
//    (no FragDepth: Scan flags), interpolants and shader output. Front / back facing changes for the cull-2 side (CW
//    front in the merged pipeline), which is visible to (a) the shader only through FrontFacing -- the tree PS module is
//    pinned by its digest and has no FrontFacing / PrimitiveId / FragDepth / StencilRef built-in, no image or buffer
//    writes (cx409::Clone: digest 78ca0c3d8526c11b, flags 0x90 = SampleMask output + kill only); (b) stencil: the
//    static ops are the same for both faces (Clone: ALWAYS / KEEP / KEEP / REPLACE on front AND back) and the dynamic
//    reference / compare mask / write mask must be equal for both faces (State.stencil_faces_equal, checked at hold);
//    (c) depth bias: disabled (Clone). No blending (Clone), colour write mask RGB on all three targets.
//  * Survival of a fragment (kill, the SampleMask output = the alpha-to-coverage emulation of the late module, one
//    sample) depends on the fragment alone, never on order.
//  * Order. Depth test GREATER_OR_EQUAL with depth write, late tests. Per sample let M = max(stored depth, depths of
//    the surviving fragments). Final depth = M and final stencil (REPLACE with the same reference iff at least one
//    survivor passes, i.e. iff some survivor has depth >= the stored one) do NOT depend on the order. The final colour
//    is that of the LAST surviving fragment (in rasterization order) whose depth equals M. Within each facing class the
//    merged draw keeps the index order of the original draw, so the result can differ only where two surviving
//    fragments of OPPOSITE facing have bit-identical D32 equal to M at one sample and different colour outputs: the
//    two-pass order makes the cull-2 one win, the index order may make the cull-6 one win.
//  * That tie case is NOT excluded by any state condition (it is geometry: crossing / coplanar leaf cards). the 3S
//    profile's model found 15 equal-D32 groups among 49 pairs on captured projections (8 with a changed winner; whether
//    those fragments survive alpha is unknown); a GPU check (158 merged pairs, both eyes, three colours + D32 +
//    S8) was byte-identical. So the lever is exact up to that measure-zero tie case; it stays OFF by default and needs
//    the pixel oracle (two eyes, day + night) before anyone calls it exact in the players' configuration.
//
// Value of debug.gta4.tree1 (read every frame, latched at the frame start): set -> it decides ("1" = on, "0" = off,
// "ab" = A/B alternation, anything else = off); empty -> the VR menu row GRAPHICS > TREE LEAVES: ONE DRAW (OFF / ON).
#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <vector>

namespace quest_tree1 {

constexpr const char* kProp = "debug.gta4.tree1";
constexpr const char* kRowKey = "tree_leaves";
constexpr int kRowDefault = 0;  // OFF: a candidate lever, not proven exact in every view (see above)

enum Mode : uint8_t { kOff = 0, kOn = 1, kAb = 2 };

struct Pick {
  uint8_t mode = kOff;
  bool from_prop = false;  // the prop decided (the row was not consulted)
};

// `len` = __system_property_get's return value (0 = unset / empty), `text` its value, `row` the menu row (1 = ON).
inline Pick Parse(int len, const char* text, int row) {
  Pick p;
  if (len > 0 && text) {
    p.from_prop = true;
    if (len == 1 && text[0] == '1') p.mode = kOn;
    else if (len == 2 && text[0] == 'a' && text[1] == 'b') p.mode = kAb;
    else p.mode = kOff;
  } else {
    p.mode = row == 1 ? kOn : kOff;
  }
  return p;
}

// The frame's latch. "ab": the common alternation of the q3s levers (quest/xr/q3s_ab.h): ON in phase 1 of the pair
// (ab_phase = quest_q3s_ab::Q3sAbPhase(frame, REC token), asked by the caller only for kAb), OFF in phase 0.
inline bool Resolve(const Pick& p, uint32_t frame, bool ab_phase = false) {
  (void)frame;
  switch (p.mode) {
    case kOn: return true;
    case kAb: return ab_phase;
    default: return false;
  }
}

// ---- the pair decision (the recorder's; the host test drives the same functions) ----
struct Geom {
  const void* block = nullptr;  // the A-full block (one geometry allocation)
  uint32_t j = 0, count = 0, first = 0, inst = 0;
  uint64_t buffer = 0, vb_off = 0, id_off = 0, ib_off = 0;
  uint32_t index32 = 0, stream = 0, id_binding = 0;
  bool operator==(const Geom&) const = default;
};
struct State {
  std::array<uint64_t, 2> sets{};    // sets 0..1 (identities)
  uint64_t image_epoch = 0, shared_off = 0;
  std::array<uint32_t, 6> stencil{}, viewport{};
  std::array<int64_t, 4> scissor{};
  std::array<uint32_t, 3> bias{};
  std::array<uint32_t, 4> blend{};
  uint32_t regs = 0, ps_bytes = 0;
  bool operator==(const State&) const = default;
};
// Bytes of the window a member reads (nd_af_runs_plan.h): [0, 4096) the VS bank prefix, of which c0..c11 come from the
// record (NdAfRecordList: L starts with c0..c11), so the prefix is compared from 192; [4096, 4112) the header
// {nwin - 1, 0, 0, 0}; [4112, 4112 + regs * 16) record 0 (slot 0: L, the PS registers, L_sh) -- as the 3S profile's Banks.
constexpr uint32_t kWinFrom = 192, kWinRecords = 4112;
inline uint32_t WinBytes(uint32_t regs) { return kWinRecords + regs * 16u - kWinFrom; }

struct Draw {
  uint64_t cb = 0;
  uint32_t frame = 0, di = 0;
  uint8_t cull = 0;        // the member key's raw cull (6, 2, other)
  bool tree = false;       // tree VS/PS, the KeyOK profile (cx409::KeyOK)
  bool twin_key = false;   // cull 2: its key with cull 6 equals the held draw's key
  bool pso = false;        // the private cull-NONE pipeline is ready
  bool head = false;       // a run head whose run may draw followers: never paired
  bool bounds = false;     // the window / PS ranges lie inside their rings, set 2 bound
  Geom g;
  State s;
  const uint8_t* win = nullptr;  // the window from kWinFrom, WinBytes(regs) long
  const uint8_t* ps = nullptr;   // the PS upload, ps_bytes long
};

enum Why : uint8_t {
  kPair = 0,   // merged
  kNoHeld,     // nothing held (or the layer emitted it already)
  kOrder,      // not the next native of the same command buffer / frame
  kCull,       // not a cull-2 tree draw
  kKey,        // pipeline key differs beyond the cull
  kPso,        // no private pipeline
  kGeom,       // block / range / instance / buffers differ
  kState,      // sets / dynamic state / shared block / register list differ
  kBank,       // a range outside its ring
  kConst,      // window or PS bytes differ
  kWhyCount
};
inline const char* WhyName(Why w) {
  static const char* const kNames[kWhyCount] = {"pair", "noheld", "order", "cull", "key",
                                                "pso",  "geom",   "state", "bank", "const"};
  return w < kWhyCount ? kNames[w] : "?";
}

inline bool FacesEqual(const std::array<uint32_t, 6>& s) { return s[0] == s[3] && s[1] == s[4] && s[2] == s[5]; }

// The cull-6 side may be held: why = kPair when it may.
inline Why Holdable(const Draw& d) {
  if (!d.tree || d.cull != 6 || d.head) return kCull;
  if (!FacesEqual(d.s.stencil)) return kState;
  if (!d.pso) return kPso;
  if (!d.bounds || !d.win || !d.ps || !d.s.ps_bytes || !d.s.regs) return kBank;
  return kPair;
}

// The current draw against the held cull-6 side: kPair = draw both as ONE (cull NONE).
inline Why Match(const Draw& h, const Draw& c) {
  if (c.cb != h.cb || c.frame != h.frame || c.di != h.di + 1) return kOrder;
  if (!c.tree || c.cull != 2 || c.head) return kCull;
  if (!c.twin_key) return kKey;
  if (!c.pso) return kPso;
  if (!(c.g == h.g)) return kGeom;
  if (!(c.s == h.s)) return kState;
  if (!c.bounds || !c.win || !c.ps || !h.win || !h.ps) return kBank;
  if ((c.win != h.win && std::memcmp(c.win, h.win, WinBytes(c.s.regs)) != 0) ||
      (c.ps != h.ps && std::memcmp(c.ps, h.ps, c.s.ps_bytes) != 0))
    return kConst;
  return kPair;
}

struct Counts {
  uint32_t frames = 0, on = 0, ab = 0, yield = 0;
  uint32_t held = 0, pairs = 0, flush = 0, late = 0, refuse = 0;
  uint64_t idx = 0;  // indices of the second sides removed
  uint32_t miss_pso = 0, why[kWhyCount] = {};
};

// ---- the model of recorder + stereo layer (host test): one held slot; any other command emits it first ----
struct Out {
  enum Kind : uint8_t { kDrawn, kMerged, kOther } kind;
  uint32_t id;  // kDrawn: the draw's id; kMerged: the held (cull-6) draw's id; kOther: the command's id
  bool operator==(const Out&) const = default;
};
class Model {
 public:
  explicit Model(std::vector<Out>* out) : out_(out) {}
  // A frame boundary: the frame's end emits a held draw (the scope's EndRendering in the layer), the latch changes.
  void Frame(bool on) {
    Flush();
    on_ = on;
    ++c.frames;
    if (on) ++c.on;
  }
  // Any command that is not a candidate draw (another draw, a target change, a clear, a resolve, the scope's end).
  void Other(uint32_t id) {
    Flush();
    out_->push_back({Out::kOther, id});
  }
  void Draw(const quest_tree1::Draw& d, uint32_t id) {
    if (on_ && held_ && d.tree && d.cull == 2) {
      const Why w = Match(h_, d);
      if (w == kPair) {
        held_ = false;
        ++c.pairs;
        c.idx += d.g.count;
        out_->push_back({Out::kMerged, hid_});
        return;
      }
      ++c.why[w];
    }
    Flush();  // the draw's own binds reach the layer: the held side first
    if (on_ && d.tree && d.cull == 6) {
      const Why w = Holdable(d);
      if (w == kPair) {
        held_ = true;
        h_ = d;
        hid_ = id;
        ++c.held;
        return;
      }
      if (w == kPso) ++c.miss_pso;
      ++c.why[w];
    }
    out_->push_back({Out::kDrawn, id});
  }
  bool held() const { return held_; }
  Counts c;

 private:
  void Flush() {
    if (!held_) return;
    held_ = false;
    ++c.flush;
    out_->push_back({Out::kDrawn, hid_});
  }
  std::vector<Out>* out_;
  bool on_ = false, held_ = false;
  quest_tree1::Draw h_{};
  uint32_t hid_ = 0;
};

}  // namespace quest_tree1
