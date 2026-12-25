#pragma once
// THROWABLES like RDR1: under WEAPON AIM = RDR1 a grenade /
// molotov in the hand is thrown by a real throwing motion. Pure (std only), host-tested in
// quest/vr/tests/vr_throw_tests.cpp (+ an oracle of RDR1's own ReleaseEstimator); the glue is quest/vr/gta4_vr_weapon.cpp
// (XR-rate hand tape, pad gate, the throw launch in the sub_8226DA80 pre-hook).
//
// RDR1 (native\src\vr):
//  - VrThrowable.h:1-30: the throw goes THROUGH THE GAME'S OWN THROW (damage, fuse, fire, inventory are the engine's); the
//    mod decides WHEN (RDR1: an RT pulse; GTA IV: the throw input below; the holding trigger never reaches the game while a throwable is in the VR hand) and
//    WHERE (the launch velocity of that projectile, substituted at projProjectile::Launch).
//  - VrThrow.h:186-268 ReleaseEstimator: peak-centred finite differences of the grip poses over the last 250 ms (XR rate),
//    glitch > 20 m/s, a downward peak redirected to the upward stroke next to it, the speed at release over 120 ms. Copied
//    below VERBATIM (only note(), which reads RDR1's ControllerSample, is left out; the runner diffs the text).
//  - VrThrowable.h:525-551 physical(): glitch -> no throw; peak < MIN SWING or release < .6 MIN SWING -> no throw (a toss /
//    put-away in RDR1); down share > .7 (> .5 for THROWN_EXPLODING) -> no throw; else the throw is posted.
//  - VrThrowableTick.h:206-234: the launch velocity = the swing's horizontal heading, elevation .35 x the release pitch
//    clamped to -10..+25 deg, speed = the game's own throw speed of that kind x clamp(THROW POWER / 1.5, .3, 3) x
//    clamp(hand speed / 6 m/s, .35, 1.2); VrThrowableTick.h:298-350 adjustLaunch: the native launch's own speed is learned.
//  - VrSettings.h:183-186 / 324-327: THROW POWER default 100 % (gain() 1.0 -> x .667), MIN SWING default 2.0 m/s.
//  - VrThrowableTick.h:186 / :243-245 (aimArc + the AIMED flight): the aimed launch = the aim direction x the game's own throw
//    speed x THROW POWER (the same nativeLaunchSpeed; the menu's AIMED SPEED 14 m/s is not read by the launch).
// GTA IV (facts: docs C9; G11:9044 sub_8226DA80, G21:16662 sub_8236DE70, G50 sub_82687A78):
//  - the player's throw task sub_82687A78 fires sub_8226F428(CWeapon, ped, matrix (its stack copy of the hand / weapon
//    object), start = the matrix position, end = start + the task's throw velocity (task+32)); the dispatcher calls
//    sub_8226DA80 (fire type 3), which hands start / end to sub_8236DE70: for projectile kinds 0 / 1 / 2 / 4 (info+160 of
//    the projectile type) the projectile's velocity IS end - start (kind 3 = rocket: normalize(end - start) * info+24).
//    So the VR launch is end = start + v_vr in the fire-type-3 pre-hook, the position stays the game's release point.
//  - the game's own throw speed of a thrown weapon = weapon info+24 (sub_82685B10: thrown flag -> lfs f1,24(info)); the
//    player's free throw (no lock target) is normalize(camera dir) x that speed (sub_82687A78 loc_82687D3C), types 0 / 1
//    scaled once more (loc_82687F78). That is RDR1's nativeLaunchSpeed of the kind: read at the launch, no learning needed.
//  - WHEN the game throws: the player's throw task 1039 (ctor sub_82686140, ProcessPed
//    sub_82686860, state task+20, throw type task+52) - state 0: NOT aiming (sub_823C5948(0): LT, or ped+580 bit) and no
//    1054 parent -> state 3 + type 4 = the DROP (sub_82687A78 loc_82687F5C: v = -(0,0,1), the GAME control "game v
//    0 0 -1 |v| 1"); aiming -> state 1. State 1: RT >= 190 (sub_82685BB0) -> type 0 + state 2 (the wind-up). State 2: RT
//    < 190 -> type 1 (short hold) / 2 (held longer, or a lock target) + state 5 -> the throw task 1058 / 1018 plays the
//    throw and fires at its release tag. So a real throw = AIM held, then RT pressed for a frame or more, then RT let go:
//    the release plays AIM (LT) -> AIM + FIRE (LT + RT) -> AIM (LT) on the pad (InputSeq below), never a bare RT pulse.
// Deviations from RDR1 (stated, not hidden): one button - the trigger (GTA IV has no grip-held item): press = hold the
// throwable, release = let go; a slow release is RDR1's AIMED throw (along the grip's forward, RDR1's aim ray; the game's speed x THROW POWER; no arc drawn), a
// hand that is not tracked at the release = the game's own throw (fallback); no visual pre-launch flight, no toss / catch,
// no AIM ASSIST, no spin (the game's projectile keeps its own).
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace gta4_vr_throw {

// ---- RDR1's estimator (VrThrow.h, namespace rdrvr::vr::throwing), tracking-space metres (OpenXR LOCAL: +y up) ----
namespace rdr1 {
using V3 = std::array<float, 3>;
namespace math {  // the subset of VrThrow.h namespace math the estimator uses (VrThrow.h:103-110, :139)
inline V3 add(V3 a,V3 b) noexcept {return {a[0]+b[0],a[1]+b[1],a[2]+b[2]};}
inline V3 sub(V3 a,V3 b) noexcept {return {a[0]-b[0],a[1]-b[1],a[2]-b[2]};}
inline V3 mul(V3 a,float s) noexcept {return {a[0]*s,a[1]*s,a[2]*s};}
inline float dot(V3 a,V3 b) noexcept {return a[0]*b[0]+a[1]*b[1]+a[2]*b[2];}
inline float length(V3 a) noexcept {return std::sqrt(dot(a,a));}
inline bool finite(V3 a) noexcept {return std::isfinite(a[0])&&std::isfinite(a[1])&&std::isfinite(a[2]);}
using Q=std::array<float,4>; // x y z w
}  // namespace math
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-private-field"  // note()'s members (note() left out)
#endif
// ==== VERBATIM VrThrow.h:189-268 (note() left out) ====
class ReleaseEstimator {
public:
    static constexpr unsigned capacity=32; // 250 ms of XR-rate samples (72..90 Hz)
    static constexpr float glitchSpeed=20.f; // m/s: faster than any hand = a tracking jump
    struct Sample {std::uint64_t ns{};V3 p{};math::Q q{0,0,0,1};};
    // redirected = the fastest interval pointed down (the dip before / the recoil after a toss) and an upward-or-level stroke at
    // least half as fast was chosen instead; downPeak = that rejected downward speed.
    struct Estimate {bool valid{},glitch{},redirected{};V3 v{},w{};float speedPeak{},speedRelease{},downPeak{};unsigned samples{};std::uint64_t peakNs{},releaseNs{};};
    void reset() noexcept {count_=0;next_=0;lastSequence_=0;}
    // one pose (tracking space) at ns; older-or-equal than the newest is ignored (the XR tape replays in time order).
    void add(std::uint64_t ns,V3 p,math::Q q) noexcept {
        Sample s{};s.ns=ns;s.p=p;s.q=q;
        if(!ns||!math::finite(s.p)||!std::isfinite(s.q[3]))return;
        if(count_){const auto& newest=ring_[(next_+capacity-1)%capacity];if(s.ns<=newest.ns)return;}
        ring_[next_]=s;next_=(next_+1)%capacity;if(count_<capacity)++count_;
    }
    // Peak-centred finite differences over the last windowNs (intervals >= 4 ms; the hand decelerates while it opens).
    // window 250 ms, "speed at release" = the fastest interval ending in the last releaseWindowNs, and a downward-dominant
    // peak gives way to the fastest upward / level local peak >= max(half of it, minUseful) - nobody tosses a revolver into the ground,
    // a fast downward interval next to a toss is the dip before it or the recoil after it.
    Estimate estimate(std::uint64_t windowNs=250'000'000,float minUseful=.8f,std::uint64_t releaseWindowNs=120'000'000) const noexcept {
        Estimate e{};if(count_<2)return e;
        std::array<Sample,capacity> s{};unsigned n=0;const auto& newest=ring_[(next_+capacity-1)%capacity];
        for(unsigned i=0;i<count_;++i){const auto& x=ring_[(next_+capacity-count_+i)%capacity];if(x.ns+windowNs>=newest.ns)s[n++]=x;}
        if(n<2)return e;
        std::array<V3,capacity> v{},w{};std::array<std::uint64_t,capacity> at{};unsigned m=0;unsigned prev=0;
        for(unsigned i=1;i<n;++i){
            const auto dtNs=s[i].ns-s[prev].ns;if(dtNs<4'000'000ull)continue;
            const float dt=float(double(dtNs)*1e-9);
            v[m]=math::mul(math::sub(s[i].p,s[prev].p),1.f/dt);
            const auto& a=s[prev].q;const auto& b=s[i].q; // dq = b * conj(a): rotation from a to b in tracking space
            math::Q d{b[3]*-a[0]+b[0]*a[3]+b[1]*-a[2]-b[2]*-a[1],b[3]*-a[1]-b[0]*-a[2]+b[1]*a[3]+b[2]*-a[0],
                      b[3]*-a[2]+b[0]*-a[1]-b[1]*-a[0]+b[2]*a[3],b[3]*a[3]-b[0]*-a[0]-b[1]*-a[1]-b[2]*-a[2]};
            if(d[3]<0)for(float& x:d)x=-x;
            const float sh=std::sqrt(d[0]*d[0]+d[1]*d[1]+d[2]*d[2]);
            w[m]=sh>1e-9f?math::mul(V3{d[0],d[1],d[2]},2.f*std::atan2(sh,d[3])/sh/dt):V3{0,0,0};
            at[m]=s[i].ns;++m;prev=i;
            // a tracking jump restarts the history (the longer window must not let an old re-acquisition veto a toss); a jump in
            // the newest interval is still reported as a glitch below
            if(math::length(v[m-1])>glitchSpeed&&i+1<n){m=0;}
        }
        if(!m)return e;
        unsigned k=0;for(unsigned i=1;i<m;++i)if(math::length(v[i])>math::length(v[k]))k=i;
        if(math::length(v[k])>glitchSpeed){e.glitch=true;e.speedPeak=math::length(v[k]);e.samples=n;return e;} // a tracking jump, never a throw
        { // A downward-dominant peak -> the toss stroke next to it (tracking space: +Y up)
            const float pk=math::length(v[k]);
            if(v[k][1]<-.5f*pk){
                int best=-1;float bs=0.f;
                for(unsigned j=0;j<m;++j){if(j==k)continue;const float sp=math::length(v[j]);
                    if(sp<std::fmax(.5f*pk,minUseful)||v[j][1]<-.2f*sp)continue;
                    if((j>0&&math::length(v[j-1])>sp)||(j+1<m&&math::length(v[j+1])>sp))continue; // local maximum only
                    if(sp>bs){bs=sp;best=int(j);}}
                if(best>=0){e.downPeak=pk;e.redirected=true;k=unsigned(best);}
            }
        }
        // peak-centred mean: the peak interval and its neighbours still at >= 85 % of the peak (a neighbour already decelerating while
        // the hand opens, or still accelerating, would pull the throw short)
        const float peak=math::length(v[k]);const unsigned lo=k?k-1:0,hi=k+1<m?k+1:k;V3 sv{},sw{};float c=0;
        for(unsigned i=lo;i<=hi;++i)if(i==k||math::length(v[i])>=.85f*peak){sv=math::add(sv,v[i]);sw=math::add(sw,w[i]);c+=1.f;}
        e.v=math::mul(sv,1.f/c);e.w=math::mul(sw,1.f/c);
        e.speedPeak=peak;e.peakNs=at[k];e.releaseNs=newest.ns;e.samples=n;
        e.speedRelease=math::length(v[m-1]);if(m>=2)e.speedRelease=std::fmax(e.speedRelease,math::length(v[m-2]));
        for(unsigned i=0;i<m;++i)if(at[i]+releaseWindowNs>=newest.ns)e.speedRelease=std::fmax(e.speedRelease,math::length(v[i]));
        e.valid=math::finite(e.v)&&math::finite(e.w);return e;
    }
    unsigned count() const noexcept {return count_;}
private:
    std::array<Sample,capacity> ring_{};unsigned count_{},next_{};
    std::uint64_t epoch_{},space_{},continuity_{},lastSequence_{};
};
// ==== END VERBATIM ====
#if defined(__clang__)
#pragma clang diagnostic pop
#endif
}  // namespace rdr1

// ---- small world math (GTA IV world: metres, +z up) ----
struct V3 {
  float x = 0, y = 0, z = 0;
};
inline V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline V3 operator*(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline float Dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline float Len(V3 a) { return std::sqrt(Dot(a, a)); }
inline bool Finite(V3 a) { return std::isfinite(a.x) && std::isfinite(a.y) && std::isfinite(a.z); }
inline V3 Norm(V3 a) {
  const float l = Len(a);
  return l > 1e-9f && std::isfinite(l) ? a * (1.f / l) : V3{};
}
inline V3 FromR(rdr1::V3 a) { return {a[0], a[1], a[2]}; }
inline rdr1::V3 ToR(V3 a) { return {a.x, a.y, a.z}; }
// Rotate v by the unit quaternion q (x y z w).
inline V3 Rotate(const std::array<float, 4>& q, V3 v) {
  const V3 u{q[0], q[1], q[2]};
  const float s = q[3];
  const V3 c1{u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z, u.x * v.y - u.y * v.x};
  const V3 t = c1 * 2.f;
  const V3 c2{u.y * t.z - u.z * t.y, u.z * t.x - u.x * t.z, u.x * t.y - u.y * t.x};
  return v + t * s + c2;
}

// ---- configuration (RDR1 defaults; debug.gta4.vr_throw_* props override) ----
constexpr int64_t kMs = 1000000;
struct Config {
  bool on = true;              // debug.gta4.vr_throw 0 = the game's own throw even under WEAPON AIM RDR1
  float gain = 1.0f;           // THROW POWER 100 % (VrSettings.h:183 default index 2 -> :324 = 1.0)
  float min_speed = 2.0f;      // MIN SWING 2.0 m/s (VrSettings.h:186 default index 1 -> :327)
  float release_speed = -1.f;  // < 0: .6 x MIN SWING (VrThrowable.h:111)
  float down_dot = .7f, explode_down_dot = .5f;  // VrThrowable.h:71
  bool aimed = true;           // a slow release = the AIMED throw (false: no throw, as RDR1's put-away)
  float full_swing = 6.f;      // VrThrowable.h:241 fullSwingMps
  float press = .60f, let_go = .35f;  // ours: trigger hysteresis (RDR1 releases on the grip / trigger state of its holsters)
  int64_t min_hold_ns = 30 * kMs;     // VrThrowable.h:88 minAimNs (a debounce only)
  int64_t max_delay_ns = 1500 * kMs;  // VrThrowable.h:88 maxDelayNs: the release waits this long for the game's launch
  int64_t explode_extra_ns = 1500 * kMs;  // VrThrowable.h:102 explodeExtraNs: + this for THROWN_EXPLODING (:140)
  int64_t window_ns = 250 * kMs, release_window_ns = 120 * kMs;  // VrThrow.h:54 windowNs / releaseWindowNs
  // ours: the game's throw input after a release (RDR1: rtPulse; GTA IV needs aim + fire + let go, see the head): each
  // phase lasts at least its ms AND seq_min_reads pad reads (a hitch never eats a phase), the whole input at most cap.
  int64_t seq_aim_ms = 200, seq_fire_ms = 300, seq_tail_ms = 500, seq_cap_ms = 3000;
  int seq_min_reads = 3;
  float default_native = 15.f;        // ours: the game's throw speed when info+24 and its launch are unreadable (m/s)
  float max_out = 40.f;               // ours: the substituted launch never faster (m/s)
};
inline int64_t MaxDelayNs(const Config& c, bool exploding) { return c.max_delay_ns + (exploding ? c.explode_extra_ns : 0); }
// VrHolsters.h:863 (throwableRelease): estimate(windowNs, max(.8 x MIN SWING, .5), releaseWindowNs)
inline float MinUseful(const Config& c) { return std::fmax(.8f * c.min_speed, .5f); }
inline float ReleaseSpeed(const Config& c) { return c.release_speed >= 0.f ? c.release_speed : .6f * c.min_speed; }
inline float GainFactor(const Config& c) { return std::clamp(c.gain / 1.5f, .3f, 3.f); }  // VrThrowable.h:244

// ---- the release verdict (RDR1 physical() order, VrThrowable.h:537-551) ----
enum Verdict : int {
  kVPhysical = 0,  // fast swing: the swing's heading (posted, the throw input)
  kVAimed,         // slow release: along the controller, the game's speed x THROW POWER (posted, the throw input)
  kVNative,        // the hand not tracked at the release: the game's own throw (the throw input, no substitution)
  kVSlow,          // slow and AIMED off: no throw
  kVDown,          // a downward release: no throw (RDR1: never thrown into the ground)
  kVGlitch,        // a tracking jump: no throw
  kVDebounce,      // released < min_hold after the press: no throw
  kVCancel,        // the throwable left the hand while held: no throw
  kVerdictCount
};
inline const char* VerdictName(int v) {
  static const char* const k[kVerdictCount] = {"PHYSICAL", "AIMED", "NATIVE", "SLOW", "DOWN", "GLITCH", "DEBOUNCE", "CANCEL"};
  return v >= 0 && v < kVerdictCount ? k[v] : "?";
}
inline bool Pulses(int v) { return v == kVPhysical || v == kVAimed || v == kVNative; }
inline int Classify(const rdr1::ReleaseEstimator::Estimate& e, bool exploding, const Config& c) {
  if (e.glitch) return kVGlitch;
  if (!e.valid || e.speedPeak < c.min_speed || e.speedRelease < ReleaseSpeed(c)) return c.aimed ? kVAimed : kVSlow;
  const float len = rdr1::math::length(e.v);
  if (e.v[1] < -c.down_dot * len || (exploding && e.v[1] < -c.explode_down_dot * len)) return kVDown;
  return kVPhysical;
}

// ---- the release brain (XR thread, every controller sample of the throwing hand) ----
struct Sample {
  int64_t ns = 0;          // the pose time (XrTime, monotonic ns)
  bool tracked = false;    // the grip pose located (LOCAL)
  V3 p;                    // LOCAL metres
  std::array<float, 4> q{0, 0, 0, 1};
  float trigger = 0.f;     // 0..1
};
struct Release {
  uint32_t seq = 0;
  int verdict = kVCancel;
  int64_t ns = 0, held_ns = 0;
  V3 v;            // the estimate (LOCAL m/s)
  V3 aim;          // the grip forward (-z of the grip pose, LOCAL) at the release
  float peak = 0.f, rel = 0.f, down_peak = 0.f;
  unsigned samples = 0;
  bool redirected = false;
};
class Brain {
 public:
  // armed: a throwable is in the player's hand (fresh); exploding: its kind (GTA IV grenade / molotov: true). Returns true
  // when this sample ended a hold (out filled; Pulses(out->verdict) = the game's throw input, InputSeq).
  bool Step(const Sample& s, bool armed, bool exploding, const Config& c, Release* out) {
    if (s.tracked) est_.add(uint64_t(s.ns), ToR(s.p), s.q);
    const bool prev = down_;
    down_ = s.trigger >= c.press ? true : s.trigger < c.let_go ? false : down_;
    if (!armed) {
      const bool was = holding_;
      holding_ = false;
      if (!was) return false;
      Fill(s, kVCancel, out);
      return true;
    }
    if (down_ && !prev) {
      holding_ = true;
      press_ns_ = s.ns;
      return false;
    }
    if (!(prev && !down_ && holding_)) return false;
    holding_ = false;
    if (s.ns - press_ns_ < c.min_hold_ns) {
      Fill(s, kVDebounce, out);
      return true;
    }
    if (!s.tracked || est_.count() < 3) {
      Fill(s, kVNative, out);
      return true;
    }
    const auto e = est_.estimate(uint64_t(c.window_ns), MinUseful(c), uint64_t(c.release_window_ns));
    Fill(s, Classify(e, exploding, c), out);
    out->v = FromR(e.v);
    out->peak = e.speedPeak;
    out->rel = e.speedRelease;
    out->down_peak = e.downPeak;
    out->samples = e.samples;
    out->redirected = e.redirected;
    return true;
  }
  bool holding() const { return holding_; }
  bool trigger_down() const { return down_; }
  uint32_t seq() const { return seq_; }
  // Drops a hold carried over a GAME stretch (WEAPON AIM GAME -> RDR1, the XR hook's g_brain_reset): everything but the
  // release counter. A fresh Brain{} restarted seq at 1 while the pad hook's InputSeq still held the last throw's seq -
  // the first throw after the switch whose seq matched it started no input (lost).
  void Reset() {
    const uint32_t keep = seq_;
    *this = Brain{};
    seq_ = keep;
  }

 private:
  void Fill(const Sample& s, int verdict, Release* out) {
    *out = Release{};
    out->seq = ++seq_;
    out->verdict = verdict;
    out->ns = s.ns;
    out->held_ns = s.ns - press_ns_;
    out->aim = Rotate(s.q, {0.f, 0.f, -1.f});
  }
  rdr1::ReleaseEstimator est_;
  bool down_ = false, holding_ = false;
  int64_t press_ns_ = 0;
  uint32_t seq_ = 0;
};

// ---- LOCAL -> game world (the camera hook's basis: OpenXR x right, y up, -z forward; gta4_vr_camera.cpp to_world) ----
struct Basis {
  V3 right{1, 0, 0}, up{0, 0, 1}, front{0, 1, 0};
};
inline V3 LocalToWorld(const Basis& b, V3 v) { return b.right * v.x + b.up * v.y + b.front * (-v.z); }

// ---- the launch plan (camera hook, the first frame after the release: the basis of that moment) ----
struct Plan {
  bool valid = false;
  uint32_t seq = 0;
  int verdict = kVNative;
  int64_t ns = 0;       // the release time (ns, the brain's clock)
  V3 dir;               // world unit direction
  float swing = 1.f;    // physical: clamp(hand speed / full swing, .35, 1.2)
  float hand = 0.f;     // physical: |v| LOCAL (m/s)
  float el_deg = 0.f;   // physical: the launch elevation
};
// VrThrowableTick.h:227-233 (beginFlight, physical): heading + compressed elevation; hs = |v| LOCAL.
inline Plan PlanPhysical(V3 v_world, float hs, V3 up, const Config& c) {
  Plan p;
  p.verdict = kVPhysical;
  up = Norm(up);
  if (!(Len(up) > .5f)) up = {0, 0, 1};
  V3 vh = v_world;
  if (Len(vh) > 1e-4f) {
    const V3 vH = vh - up * Dot(vh, up);
    const float hz = Len(vH);
    if (hz > 1e-4f) {
      const float pitch = std::atan2(Dot(vh, up), hz);
      const float el = std::clamp(.35f * pitch, -.1745f, .4363f);
      vh = Norm(vH) * std::cos(el) + up * std::sin(el);
      p.el_deg = el * 57.29578f;
    }
  }
  p.dir = Norm(vh);
  p.hand = hs;
  p.swing = hs > 1e-3f ? std::clamp(hs / c.full_swing, .35f, 1.2f) : .35f;
  p.valid = Finite(p.dir) && Len(p.dir) > .5f;
  return p;
}
inline Plan PlanAimed(V3 aim_world) {
  Plan p;
  p.verdict = kVAimed;
  p.dir = Norm(aim_world);
  p.valid = Finite(p.dir) && Len(p.dir) > .5f;
  return p;
}

// ---- the launch (main thread, the sub_8226DA80 pre-hook of the player's throwable) ----
// GTA IV eWeapon (gta4_vr_cheats.cpp): 4 grenade, 5 molotov; both explode (RDR1 THROWN_EXPLODING rules).
inline bool ThrowableType(int type, uint32_t info_flags) { return type == 4 || type == 5 || (info_flags & 0x40u); }
inline bool VelocityKind(int kind) { return kind == 0 || kind == 1 || kind == 2 || kind == 4; }  // end - start = velocity
enum LaunchWhy : int {
  kLOk = 0,
  kLOff,         // WEAPON AIM GAME / vr_throw 0
  kLNotPlayer,
  kLNotThrow,    // not a throwable (firearm projectile: C2)
  kLKind,        // the projectile kind is not velocity = end - start
  kLGameRay,     // start / end not finite
  kLNoRelease,   // no VR release waiting (the game's throw)
  kLStale,       // the release older than max_delay
  kLNative,      // the release was NATIVE (untracked hand)
  kLPlan,        // no world plan (no first-person basis)
  kLWhyCount
};
inline const char* LaunchWhyName(int w) {
  static const char* const k[kLWhyCount] = {"ok", "off", "notplayer", "notthrow", "kind", "gameray", "norelease", "stale",
                                            "native", "noplan"};
  return w >= 0 && w < kLWhyCount ? k[w] : "?";
}
struct LaunchIn {
  bool rdr1 = false, player = false, throwable = false;
  int kind = -1;
  V3 start, end;          // the dispatcher's copies (*r6 / *r7)
  bool pending = false;   // a posted release not launched yet
  int64_t now_ns = 0;
  Plan plan;              // the pending release's plan (plan.seq == the release)
  float learned = 0.f;    // the last native throw speed seen (> 1 = known)
  bool exploding = true;  // GTA IV grenade / molotov = RDR1 THROWN_EXPLODING (the longer launch wait)
  float info_speed = NAN; // the weapon's own throw speed, info+24 (sub_82685B10)
  int task_type = -1;     // the throw task's type (1018 task+76: 1 / 2 throw, 4 drop; -1 unknown), the log only
};
enum NativeSrc : int { kNInfo = 0, kNGame, kNLearned, kNDefault };
inline const char* NativeSrcName(int s) {
  static const char* const k[4] = {"info", "game", "learned", "default"};
  return s >= 0 && s < 4 ? k[s] : "?";
}
struct LaunchOut {
  int why = kLOff;
  V3 v_game, v_out, end;
  float native = 0.f, speed = 0.f;
  int native_src = kNDefault;
  int task_type = -1;  // in.task_type (the log)
};
// The game's own throw speed of the kind (RDR1 nativeLaunchSpeed): info+24 when sane, else this launch's |end - start|
// (a drop is |v| 1: not a throw speed), else the learned one, else default_native.
inline float NativeSpeed(float info_speed, float game, float learned, const Config& c, int* src) {
  if (std::isfinite(info_speed) && info_speed > 1.f && info_speed < 100.f) {
    *src = kNInfo;
    return info_speed;
  }
  if (std::isfinite(game) && game > 1.f) {
    *src = kNGame;
    return game;
  }
  if (std::isfinite(learned) && learned > 1.f) {
    *src = kNLearned;
    return learned;
  }
  *src = kNDefault;
  return c.default_native;
}
inline LaunchOut DecideLaunch(const LaunchIn& in, const Config& c) {
  LaunchOut o;
  o.task_type = in.task_type;
  if (Finite(in.start) && Finite(in.end)) o.v_game = in.end - in.start;
  const auto refuse = [&o](int w) {
    o.why = w;
    return o;
  };
  if (!in.rdr1 || !c.on) return refuse(kLOff);
  if (!in.player) return refuse(kLNotPlayer);
  if (!in.throwable) return refuse(kLNotThrow);
  if (!VelocityKind(in.kind)) return refuse(kLKind);
  if (!Finite(in.start) || !Finite(in.end)) return refuse(kLGameRay);
  if (!in.pending) return refuse(kLNoRelease);
  if (in.now_ns < in.plan.ns || in.now_ns - in.plan.ns > MaxDelayNs(c, in.exploding)) return refuse(kLStale);
  if (in.plan.verdict == kVNative) return refuse(kLNative);
  if (!in.plan.valid) return refuse(kLPlan);
  o.native = NativeSpeed(in.info_speed, Len(o.v_game), in.learned, c, &o.native_src);
  // VrThrowableTick.h:233 (physical: x swing) / :186 (aimed: the shown arc's velocity, no swing factor)
  float speed = o.native * GainFactor(c) * (in.plan.verdict == kVPhysical ? in.plan.swing : 1.f);
  if (!(speed > 0.f) || !std::isfinite(speed)) return refuse(kLPlan);
  speed = std::min(speed, c.max_out);
  o.speed = speed;
  o.v_out = in.plan.dir * speed;
  o.end = in.start + o.v_out;
  o.why = kLOk;
  return o;
}

// ---- the throw input + the trigger gate (the game's pad read; any thread) ----
// armed: a throwable in hand + WEAPON AIM RDR1 + on foot + first person (fresh); tape: the XR hand tape is alive (else
// the triggers pass through: the game's throw). While armed the real RT never reaches the game (VrThrowable.h:31-32).
// A release posts the throw input. RDR1 pulses RT (its throw task fires on a press); GTA IV's player throw task 1039
// (sub_82686860) drops the grenade at the feet (type 4, v (0,0,-1)) on a bare RT and throws only after AIM (LT) ->
// AIM + FIRE (RT >= 190, sub_82685BB0) -> FIRE let go (state 2 -> type 1/2 -> 1058 -> 1018 -> sub_8226F428). The
// sequence: kSeqAim LT 255, kSeqFire LT + RT 255, kSeqTail LT 255 (RT let go: the throw), then none. Each phase lasts
// seq_*_ms AND seq_min_reads reads; the whole input is capped by seq_cap_ms (then dropped: a hung read never holds LT).
// The guest offsets the glue reads (proved in the head comment; docs C9 "").
constexpr uint32_t kInfoThrowSpeed = 24;  // weapon info + 24: the thrown weapon's throw speed (sub_82685B10)
constexpr uint32_t kTask1039State = 20, kTask1039Type = 52;  // the player's throw task 1039 (sub_82686860)
constexpr uint32_t kTask1018Type = 76;                       // the throw task 1018 (sub_82687A78: lwz r11,76(r29))
inline const char* Task1039StateName(int s) {
  static const char* const k[6] = {"start", "hold aimed", "wind-up (fire held)", "hold unaimed (drop)", "?", "finished"};
  return s >= 0 && s < 6 ? k[s] : "?";
}
inline const char* TaskTypeName(int t) {
  switch (t) {
    case -1: return "none";
    case 0: return "wind-up";
    case 1: return "throw short";
    case 2: return "throw long";
    case 4: return "DROP";
    default: return "?";
  }
}
// The 1039 task's end by its type: 0 none (-1), 1 throw (1 / 2), 2 drop (4), 3 other.
enum TaskEnd : int { kEndNone = 0, kEndThrow, kEndDrop, kEndOther, kTaskEndCount };
inline int TaskEndIndex(int type) {
  return type == -1 ? kEndNone : (type == 1 || type == 2) ? kEndThrow : type == 4 ? kEndDrop : kEndOther;
}
enum SeqPhase : int { kSeqNone = 0, kSeqAim, kSeqFire, kSeqTail, kSeqPhaseCount };
inline const char* SeqPhaseName(int p) {
  static const char* const k[kSeqPhaseCount] = {"none", "aim", "fire", "tail"};
  return p >= 0 && p < kSeqPhaseCount ? k[p] : "?";
}
struct InputSeq {
  uint32_t seq = 0;          // the release it throws (0 = idle)
  int64_t start_ms = 0;      // the input's start
  int phase = kSeqNone;      // the current phase
  int64_t phase_ms = 0;      // the current phase's start
  int reads = 0;             // the current phase's reads so far
  int64_t took_ms[kSeqPhaseCount] = {};  // per phase: how long it lasted (the log)
  int took_reads[kSeqPhaseCount] = {};   // per phase: its reads (the log)
  bool done = false, capped = false;     // finished (all phases / the cap); the glue logs once and clears seq
};
// The pad hook (ThrowPad): does the published release `seq` start a new input? (not 0, not the one already run)
inline bool SeqIsNew(const InputSeq& s, uint32_t seq) { return seq != 0 && seq != s.seq; }
inline InputSeq SeqStart(uint32_t seq, int64_t now_ms) {
  InputSeq s;
  s.seq = seq;
  s.start_ms = s.phase_ms = now_ms;
  s.phase = seq ? kSeqAim : kSeqNone;
  s.done = !seq;
  return s;
}
inline int64_t SeqPhaseMs(int phase, const Config& c) {
  return phase == kSeqAim ? c.seq_aim_ms : phase == kSeqFire ? c.seq_fire_ms : phase == kSeqTail ? c.seq_tail_ms : 0;
}
// One pad read: advances the phase when its time AND reads are both met (several phases may not pass in one read: each
// phase needs its own reads), counts this read into the phase it returns. Returns the phase this read must present.
inline int SeqRead(InputSeq& s, int64_t now_ms, const Config& c) {
  if (!s.seq || s.done || s.phase == kSeqNone) return kSeqNone;
  if (now_ms - s.start_ms >= c.seq_cap_ms || now_ms < s.start_ms) {
    s.took_ms[s.phase] = now_ms - s.phase_ms;
    s.took_reads[s.phase] = s.reads;
    s.phase = kSeqNone;
    s.done = s.capped = true;
    return kSeqNone;
  }
  if (now_ms - s.phase_ms >= SeqPhaseMs(s.phase, c) && s.reads >= c.seq_min_reads) {
    s.took_ms[s.phase] = now_ms - s.phase_ms;
    s.took_reads[s.phase] = s.reads;
    if (s.phase == kSeqTail) {
      s.phase = kSeqNone;
      s.done = true;
      return kSeqNone;
    }
    ++s.phase;
    s.phase_ms = now_ms;
    s.reads = 0;
  }
  ++s.reads;
  return s.phase;
}
// debug.gta4.vr_throw_seq "<aim ms>,<fire ms>,<tail ms>" (unattended tuning): each 30..1500 ms, else the defaults kept.
inline bool ParseSeq(const char* text, Config* c) {
  if (!text || !*text) return false;
  long v[3] = {};
  const char* p = text;
  for (int i = 0; i < 3; ++i) {
    char* e = nullptr;
    v[i] = std::strtol(p, &e, 10);
    if (e == p || v[i] < 30 || v[i] > 1500) return false;
    if (i < 2) {
      if (*e != ',') return false;
      p = e + 1;
    } else if (*e) {
      return false;
    }
  }
  c->seq_aim_ms = v[0];
  c->seq_fire_ms = v[1];
  c->seq_tail_ms = v[2];
  return true;
}
struct GateOut {
  uint8_t lt = 0, rt = 0;
  bool inject = false;  // the input sequence drives the pad (the glue marks the pad connected, bumps the packet)
};
inline GateOut GatePad(bool armed, bool tape, int phase, uint8_t lt_real, uint8_t rt_real) {
  GateOut g;
  if (phase == kSeqAim || phase == kSeqFire || phase == kSeqTail) {  // a started throw finishes even if disarmed
    g.lt = 255;
    g.rt = phase == kSeqFire ? 255 : 0;
    g.inject = true;
    return g;
  }
  g.lt = lt_real;
  g.rt = armed && tape ? 0 : rt_real;
  return g;
}

// ---- the unattended synthetic swing (debug.gta4.vr_throw_fake "<peak m/s>[,<pitch deg>[,<period s>]]") ----
// One throw per period: 0..1 s the trigger held at rest, 1.0..1.3 s a swing along the head's yaw forward tilted by pitch
// with speed peak * sin(pi u) (the trigger let go at the peak, u = .5), 2..3 s a slow return (1/3 of the swing per s),
// the trigger off until the next period. Returns the offset along the swing (m) and the trigger.
struct FakeCfg {
  float peak = 0.f, pitch_deg = 20.f, period = 4.f;
};
inline bool ParseFake(const char* text, FakeCfg* f) {
  *f = FakeCfg{};
  if (!text || !*text) return false;
  float v[3] = {0.f, 20.f, 4.f};
  int n = 0;
  const char* p = text;
  while (n < 3 && *p) {
    char* e = nullptr;
    const float x = std::strtof(p, &e);
    if (e == p) break;
    v[n++] = x;
    p = *e == ',' ? e + 1 : e;
    if (*e != ',') break;
  }
  if (n < 1 || !(v[0] > 0.f) || v[0] > 20.f || !std::isfinite(v[1]) || !(v[2] >= 2.f) || v[2] > 60.f) return false;
  f->peak = v[0];
  f->pitch_deg = std::clamp(v[1], -80.f, 80.f);
  f->period = v[2];
  return true;
}
struct FakePose {
  float along = 0.f, trigger = 0.f;
};
inline FakePose FakeAt(const FakeCfg& f, double t_s) {
  FakePose r;
  const double ph = std::fmod(std::max(0.0, t_s), double(f.period));
  const float d = f.peak * 0.6f / 3.14159265f;  // the full swing: integral of peak sin(pi u) over 0.3 s
  if (ph < 1.0) {
    r.trigger = 1.f;
  } else if (ph < 1.3) {
    const float u = float((ph - 1.0) / 0.3);
    r.along = f.peak * 0.3f / 3.14159265f * (1.f - std::cos(3.14159265f * u));
    r.trigger = u < .5f ? 1.f : 0.f;
  } else if (ph < 2.0) {
    r.along = d;
  } else if (ph < 3.0) {
    r.along = d * float(3.0 - ph);
  }
  return r;
}

// ---- the C9 log ----
struct Stats {
  uint32_t verdict[kVerdictCount] = {};
  uint32_t inputs = 0, inputs_capped = 0, launches = 0, overridden = 0, expired = 0, gated_reads = 0;
  uint32_t why[kLWhyCount] = {};
  uint32_t task_end[kTaskEndCount] = {};  // the player's 1039 task ends (none / throw / drop / other)
};
// The game's drop (task 1039 type 4, sub_82687A78 loc_82687F5C): v = -(0,0,1) -> |v| 1 straight down.
inline bool IsDrop(V3 v) { return Finite(v) && std::fabs(v.z + 1.f) < .05f && std::fabs(v.x) < .05f && std::fabs(v.y) < .05f; }
inline int FormatSeq(char* out, size_t n, const InputSeq& s) {
  return std::snprintf(out, n, "throw input #%u %s | aim %lld ms %d reads | fire %lld ms %d reads | tail %lld ms %d reads",
                       s.seq, s.capped ? "CAPPED" : "done", (long long)s.took_ms[kSeqAim], s.took_reads[kSeqAim],
                       (long long)s.took_ms[kSeqFire], s.took_reads[kSeqFire], (long long)s.took_ms[kSeqTail],
                       s.took_reads[kSeqTail]);
}
inline int FormatRelease(char* out, size_t n, const Release& r, bool fake) {
  return std::snprintf(out, n,
                       "throw release #%u %s%s held %lld ms | peak %.2f rel %.2f m/s samples %u%s down %.2f | v local "
                       "%.2f %.2f %.2f aim %.2f %.2f %.2f",
                       r.seq, VerdictName(r.verdict), fake ? " (fake swing)" : "", (long long)(r.held_ns / kMs), r.peak,
                       r.rel, r.samples, r.redirected ? " redirected" : "", r.down_peak, r.v.x, r.v.y, r.v.z, r.aim.x,
                       r.aim.y, r.aim.z);
}
inline int FormatLaunch(char* out, size_t n, uint32_t count, int type, int kind, const LaunchOut& o, const Plan& p,
                        int64_t delay_ms) {
  int k = std::snprintf(out, n, "throw launch %u w %d kind %d task type %d %s | game v %.2f %.2f %.2f |v| %.2f%s",
                        count, type, kind, o.task_type, o.why == kLOk ? "OVERRIDE" : LaunchWhyName(o.why), o.v_game.x,
                        o.v_game.y, o.v_game.z, Len(o.v_game), IsDrop(o.v_game) ? " DROP" : "");
  if (k >= 0 && size_t(k) < n && o.why == kLOk)
    k += std::snprintf(out + k, n - size_t(k),
                       " | out v %.2f %.2f %.2f |v| %.2f (%s #%u native %.2f %s swing %.2f hand %.2f el %.1f deg) | "
                       "release->launch %lld ms",
                       o.v_out.x, o.v_out.y, o.v_out.z, o.speed, VerdictName(p.verdict), p.seq, o.native,
                       NativeSrcName(o.native_src), p.swing,
                       p.hand, p.el_deg, (long long)delay_ms);
  return k;
}
inline int FormatStats(char* out, size_t n, const Stats& s) {
  int k = std::snprintf(out, n, "throw sum releases");
  for (int v = 0; v < kVerdictCount && k >= 0 && size_t(k) < n; ++v)
    k += std::snprintf(out + k, n - size_t(k), " %s %u", VerdictName(v), s.verdict[v]);
  if (k >= 0 && size_t(k) < n)
    k += std::snprintf(out + k, n - size_t(k), " | inputs %u capped %u gated reads %u | launches %u override %u expired %u |",
                       s.inputs, s.inputs_capped, s.gated_reads, s.launches, s.overridden, s.expired);
  for (int w = kLOff; w < kLWhyCount && k >= 0 && size_t(k) < n; ++w)
    k += std::snprintf(out + k, n - size_t(k), " %s %u", LaunchWhyName(w), s.why[w]);
  if (k >= 0 && size_t(k) < n)
    k += std::snprintf(out + k, n - size_t(k), " | task 1039 ends throw %u drop %u none %u other %u",
                       s.task_end[kEndThrow], s.task_end[kEndDrop], s.task_end[kEndNone], s.task_end[kEndOther]);
  return k;
}

}  // namespace gta4_vr_throw
