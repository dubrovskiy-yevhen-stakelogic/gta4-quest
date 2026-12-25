// Static / dynamic sun shadow layers. Pure logic (std only, host-tested by
// quest/m53/tests/m53_tests.cpp):
//   - the caster class filter shared by the measurement arms and the split's frame kinds,
//   - the S1 census of draw-command executions inside the sun cascade windows,
//   - the light-basis comparison (drawn atlas vs the receiver's consumer slot),
//   - the split planner (frame kinds of the held static layer + fresh dynamic layer, fuse).
// Mutants for the negative controls: -DM53_MUTANT=<n> (quest/m53/tests/run_m53_tests.sh).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

#ifndef M53_MUTANT
#define M53_MUTANT 0
#endif

namespace quest_m53 {

// ---- guest facts (verified against the sources, see the track document section 2) ---------------------------------
inline constexpr uint32_t kSunPhaseVtable = 0x82023814u;  // CRenderPhaseWarpShadow (quest/vr/gta4_vr_carshadow_logic.h)
inline constexpr uint32_t kTypeBuilding = 1, kTypeVehicle = 2, kTypePed = 3;  // (entity+40 >> 22) & 15
// CDrawFragDC (ctor sub_821C06E8 stores vtable 0x820015A8 and the u16 arg r4 at +70; the executor sub_821BFCA8 loads
// that u16 and indexes the pointer table 0x82B3A1A0 with it: G4:45054-45080, G4:46738-46790). The u16 is a MODEL
// INDEX: the only creator sub_8244BDE0 passes its entity's u16 +46 (G29:18304-18313, ctor call 18521) and the table is
// the model-info pointer table (gta4_native_hooks.cpp SdcVisTest, quest/sdc/sdc_census.h).
inline constexpr uint32_t kFragIndexOff = 70;
inline constexpr uint32_t kEntityModelIndexOff = 46;
inline constexpr uint32_t kModelInfoTable = 0x82B3A1A0u;
// The basis bytes T-hold hashes (gta4_sun_stagger.inc kSstgHashOff / kSstgHashLen): every receiver input lies inside.
inline constexpr uint32_t kBasisOff = 16, kBasisLen = 176;

inline uint32_t EntityType(uint32_t word40) { return (word40 >> 22) & 0xFu; }
inline bool IsDynamicType(uint32_t type) {
#if M53_MUTANT == 1
  return type == kTypeVehicle;  // mutant: peds forgotten
#else
  return type == kTypeVehicle || type == kTypePed;
#endif
}

// ---- the class filter ----------------------------------------------------------------------------------------------
// What a sun-phase visibility scan leaves out of the atlas. Arms (gta4_quest_m53_arm) and split kinds use the same
// two filters: kStaticOnly draws everything but vehicles / peds, kDynamicOnly only vehicles / peds.
enum class Filter : uint8_t { kAll = 0, kStaticOnly = 1, kDynamicOnly = 2 };

inline bool Drops(Filter f, bool sun_phase, uint32_t type) {
  if (!sun_phase || f == Filter::kAll) return false;
  const bool dyn = IsDynamicType(type);
#if M53_MUTANT == 2
  return f == Filter::kStaticOnly ? !dyn : dyn;  // mutant: filters swapped
#else
  return f == Filter::kStaticOnly ? dyn : !dyn;
#endif
}

inline Filter ArmFilter(uint32_t arm) {
  return arm == 1 ? Filter::kStaticOnly : arm == 2 ? Filter::kDynamicOnly : Filter::kAll;
}

// ---- S1 census ----------------------------------------------------------------------------------------------------
// Draw-command executions on the render thread between a cascade begin (sub_82272428) and its end (sub_822728D8).
enum Cls : uint8_t { kClsStatic = 0, kClsFrag = 1, kClsPed = 2, kClsPlayer = 3, kClsCount = 4 };
// The frame kind T-hold gave the window: drawn (redraw / not owned / off), held (hold / night: the D3D hooks drop the
// window's draws), undecided (no decision yet: the count happened before the first shadow command).
enum Kind : uint8_t { kKindDrawn = 0, kKindHeld = 1, kKindUndecided = 2, kKindCount = 3 };
inline constexpr uint32_t kWedges = 4;  // cascade ids 0..3 (-X, +X, -Y, +Y); anything else counts as wedge 4

// T-hold's FrameState (quest/m28/m28_thold.h: 0 off, 1 undecided, 2 hold, 3 redraw, 4 night, 5 not owned).
inline Kind KindOf(uint8_t thold_state) {
  if (thold_state == 2 || thold_state == 4) return kKindHeld;
#if M53_MUTANT == 3
  return kKindDrawn;  // mutant: undecided counted as drawn
#else
  if (thold_state == 1) return kKindUndecided;
  return kKindDrawn;
#endif
}

inline uint32_t WedgeOf(int32_t cascade) { return cascade >= 0 && cascade < int32_t(kWedges) ? uint32_t(cascade) : kWedges; }

struct CensusWindow {
  // [kind][wedge 0..4][class]
  std::array<std::array<std::array<uint64_t, kClsCount>, kWedges + 1>, kKindCount> n{};
  std::array<uint64_t, kKindCount> windows{};   // cascade ends seen per kind
  std::array<uint64_t, kKindCount> own_model_frag{};  // frag commands of the player's vehicle model
  std::array<uint64_t, kKindCount> frag_vehicle{};    // frag commands whose model info is of the vehicle model class
  uint64_t outside = 0;                           // commands of the four classes outside any window (not counted)

  void Add(Kind k, uint32_t wedge, Cls c) { ++n[k][wedge > kWedges ? kWedges : wedge][c]; }
  uint64_t Total(Kind k, Cls c) const {
    uint64_t t = 0;
    for (const auto& w : n[k]) t += w[c];
    return t;
  }
};

// Render-thread window state: open between a begin and its end (nesting is not expected; a second begin re-opens).
struct WindowTracker {
  bool open = false;
  uint32_t wedge = kWedges;
  void Begin(int32_t cascade) {
    open = true;
    wedge = WedgeOf(cascade);
  }
  void End() {
#if M53_MUTANT == 4
    // mutant: the window never closes
#else
    open = false;
#endif
    wedge = kWedges;
  }
};

// ---- basis comparison ---------------------------------------------------------------------------------------------
// Bytes [kBasisOff, kBasisOff + kBasisLen) of two 256-byte slots: the first differing offset or -1.
inline int32_t BasisDiff(const uint8_t* a, const uint8_t* b) {
  for (uint32_t i = kBasisOff; i < kBasisOff + kBasisLen; ++i) {
#if M53_MUTANT == 5
    if (i >= 128) break;  // mutant: the receiver matrix (+128..+191) not compared
#endif
    if (a[i] != b[i]) return int32_t(i);
  }
  return -1;
}

// ---- the split planner ----------------------------------------------------------------------------------------------
// Frame kinds of the split (docs section 4):
//   kToday         the existing T-hold hold / redraw (fail closed: everything not proven goes here);
//   kFull          a full redraw (static + dynamic casters), the receivers' basis changed: the whole atlas is fresh;
//   kStaticCapture the window draws static casters only; the recorder saves d0 (depth) before R0 as the static layer
//                  and drops R0 / smartblit / R1, so texture 15 keeps the previous frame's complete atlas (drawn with
//                  the same basis: a capture is only planned when the previous frame was kFull or kDynamic with the
//                  same basis hash);
//   kDynamic       the window draws vehicles / peds only on top of the restored static layer (depth copy, stencil
//                  cleared to the learned value before the marks), then the normal tail.
enum class FrameKind : uint8_t { kToday = 0, kFull = 1, kStaticCapture = 2, kDynamic = 3 };

inline Filter FilterOf(FrameKind k) {
  return k == FrameKind::kStaticCapture ? Filter::kStaticOnly
         : k == FrameKind::kDynamic     ? Filter::kDynamicOnly
                                        : Filter::kAll;
}

enum Refusal : uint8_t {
  kRefOff = 0,       // cvar 0
  kRefNotOwned,      // T-hold / slice 1 does not own the frame (EVERY FRAME, OFF, diagnostics)
  kRefNight,         // night cut: the atlas is not drawn
  kRefFused,         // too many faults: off for the session
  kRefCount
};
enum Trigger : uint8_t {
  kTrigFirst = 0,  // no static layer yet
  kTrigBasis,      // basis hash changed (re-centre, K10, row, jump)
  kTrigLight,      // sun direction moved (the static layer's light differs)
  kTrigInvalid,    // invalidation: shape / image re-creation / force serial / fault / view turn
  kTrigAge,        // static layer older than the refresh age (streaming / LOD membership without a signal)
  kTrigCount
};

struct PlanIn {
  bool enabled = false;    // gta4_quest_m53_split != 0
  bool owned = false;      // T-hold + slice 1 own the frame (SstgHoldOwned)
  bool night = false;
  uint64_t basis_hash = 0;  // consumer slot hash (+16..+191)
  float sun_delta_deg = 0;  // sun direction change since the static layer was drawn
  bool invalidate = false;  // see kTrigInvalid
  int64_t now_ns = 0;
};

struct PlanParams {
  float sun_deg = 0.25f;           // the static layer's light tolerance
  int64_t static_max_ns = 2000000000;  // 2 s: refresh for streaming / LOD membership changes
  uint32_t fuse_faults = 3;        // faults ...
  uint64_t fuse_window = 600;      // ... within this many frames disable the split for the session (RDR1 fuse)
};

class Planner {
 public:
  PlanParams p;
  // stats
  std::array<uint64_t, 4> kinds{};
  std::array<uint64_t, kRefCount> refused{};
  std::array<uint64_t, kTrigCount> triggers{};
  uint64_t faults = 0;

  FrameKind Plan(const PlanIn& in) {
    ++frame_;
    const FrameKind k = Decide(in);
    ++kinds[size_t(k)];
    last_ = k;
    return k;
  }
  // The recorder's outcome of a planned frame (fed back with a frame or more of latency). ok = false: the frame fell
  // back to today's path (copy refused, window shape unexpected, no static image, GPU trip ...): the static layer is
  // dropped and the fault counts toward the fuse. (The recorder never restores a layer it does not hold: it refuses
  // a kDynamic frame on its own, so the optimistic have_static_ below cannot draw a wrong picture.)
  void Result(bool ok) {
    if (ok) return;
    have_static_ = false;
    prev_complete_ = false;
    ++faults;
    fault_frames_[fault_head_++ % fault_frames_.size()] = frame_;
  }
  bool fused() const {
    if (p.fuse_faults == 0 || faults < p.fuse_faults) return false;
    // the p.fuse_faults latest faults within p.fuse_window frames
    const size_t n = fault_frames_.size();
    const uint64_t newest = fault_frames_[(fault_head_ + n - 1) % n];
    const uint64_t oldest = fault_frames_[(fault_head_ + n - p.fuse_faults) % n];
    return newest - oldest < p.fuse_window;
  }
  bool have_static() const { return have_static_; }
  void Reset() { have_static_ = prev_complete_ = false; }

 private:
  FrameKind Decide(const PlanIn& in) {
    if (!in.enabled) return Refuse(kRefOff);
    if (fused_latched_ || fused()) {
      fused_latched_ = true;
      return Refuse(kRefFused);
    }
    if (!in.owned) return Refuse(kRefNotOwned);
    if (in.night) return Refuse(kRefNight);
    // A complete atlas drawn with this frame's basis must exist before a capture frame may keep texture 15.
    int trig = -1;
    if (!have_static_) trig = kTrigFirst;
    else if (in.basis_hash != static_hash_) trig = kTrigBasis;
    else if (in.sun_delta_deg > p.sun_deg) trig = kTrigLight;
    else if (in.invalidate) trig = kTrigInvalid;
    else if (in.now_ns - static_ns_ >= p.static_max_ns) trig = kTrigAge;
    if (in.invalidate || (have_static_ && in.basis_hash != static_hash_)) have_static_ = false;
    if (trig < 0) {
      prev_complete_ = true;
      prev_hash_ = in.basis_hash;
      return FrameKind::kDynamic;
    }
    ++triggers[size_t(trig)];
#if M53_MUTANT == 6
    const bool can_capture = true;  // mutant: capture right after a basis change (texture 15 of another basis)
#else
    const bool can_capture = prev_complete_ && prev_hash_ == in.basis_hash && !in.invalidate;
#endif
    if (can_capture) {
      // optimistic: the layer exists from the next frame on unless Result(false) arrives
      have_static_ = true;
      static_hash_ = in.basis_hash;
      static_ns_ = in.now_ns;
      prev_complete_ = false;  // texture 15 is kept, not refreshed, on a capture frame
      return FrameKind::kStaticCapture;
    }
    have_static_ = false;  // a triggered layer is never restored again: the next capture replaces it
    prev_complete_ = true;
    prev_hash_ = in.basis_hash;
    return FrameKind::kFull;
  }
  FrameKind Refuse(Refusal r) {
    ++refused[r];
    prev_complete_ = false;  // a today's frame: hold or redraw, the planner cannot tell texture 15's basis
    have_static_ = r == kRefNight ? false : have_static_;
    if (r == kRefNotOwned || r == kRefFused || r == kRefOff) have_static_ = false;
    return FrameKind::kToday;
  }

  uint64_t frame_ = 0;
  FrameKind last_ = FrameKind::kToday;
  bool have_static_ = false, prev_complete_ = false, fused_latched_ = false;
  uint64_t static_hash_ = 0, prev_hash_ = 0;
  int64_t static_ns_ = 0;
  std::array<uint64_t, 8> fault_frames_{};
  size_t fault_head_ = 0;
};

// ---- dump bookkeeping -----------------------------------------------------------------------------------------------
// A dump request (gta4_quest_m53_dump changed to a non-zero value) wants `want_held` held and `want_drawn` drawn frames.
struct DumpRequest {
  uint32_t serial = 0;  // the cvar value of the request
  uint32_t want_held = 0, want_drawn = 0;
  // A new cvar value starts a request; the same value again does nothing (latched every few frames).
  bool Arm(uint32_t cvar, uint32_t per_kind) {
    if (cvar == 0 || cvar == serial) return false;
    serial = cvar;
    want_held = want_drawn = per_kind;
    return true;
  }
  // Whether a frame of this kind is dumped (and consumes it).
  bool Take(bool held) {
    uint32_t& w = held ? want_held : want_drawn;
#if M53_MUTANT == 7
    return w != 0;  // mutant: never consumed
#else
    if (!w) return false;
    --w;
    return true;
#endif
  }
  bool pending() const { return want_held || want_drawn; }
};

// FNV-1a over the basis bytes (the planner's basis hash; T-hold keeps its own).
inline uint64_t BasisHash(const uint8_t* slot) {
  uint64_t h = 1469598103934665603ull;
  for (uint32_t i = kBasisOff; i < kBasisOff + kBasisLen; ++i) h = (h ^ slot[i]) * 1099511628211ull;
  return h;
}

}  // namespace quest_m53
