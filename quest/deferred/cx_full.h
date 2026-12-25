// Interface shared by V26 stereo_tape and graphics_system. Recorder thread only. Both
// TUs include this header after Vulkan and the project std headers.
#ifndef CX_FULL_PERMIT_V1_H
#define CX_FULL_PERMIT_V1_H
extern "C" __attribute__((visibility("default"))) uint64_t
CxFullPermitV1(VkCommandBuffer cb, uint64_t previous, uint32_t* reason) noexcept;
namespace cxfull_v1 {
enum Reason : uint32_t {
  ok, owner, configuration, reset, resource, census, plan, query, busy, geometry, warm,
  tail, changed, profile, no_device, count
};
inline bool On(const char* text) noexcept {
  return text && text[0]=='1' && !text[1];
}
inline bool Dry(uint64_t key) noexcept { return (uint32_t(key)&7u)==5u; }
inline bool Pair(uint64_t key) noexcept { return (uint32_t(key)&7u)==6u; }
inline bool Token(uint64_t proof, uint64_t expect) noexcept {
  return uint32_t(proof)>=8u && (proof>>32)!=0u && (Dry(proof)||Pair(proof)) && (!expect||expect==proof);
}
template<class P, class F, class X>
inline uint64_t Check(const P& p, const F& fp, const X& x, const bool on_l,
                      uint32_t active, uint64_t previous, uint32_t* why) noexcept {
  if (p.frame!=active || p.frame<8u || (!Dry(active)&&!Pair(active))) { *why=configuration;return 0; }
  if (fp.census) { *why=census;return 0; }
  if (fp.stopped || fp.cand<1 || fp.stop_reason!=-1 || p.permit || p.query) { *why=plan;return 0; }
  if (!x.active || !x.seq || x.mode || x.empty!=1 || x.shapes!=1 || x.marked!=1 || x.ok!=1 ||
      x.bad || x.draws<1 || x.ordinal<0 || x.ordinal>=fp.cand) { *why=geometry;return 0; }
  if (p.streak<8 || p.last_gmrt!=0) { *why=warm;return 0; }
  if (Dry(active)) {
    if (p.reserved || p.at_anchor || on_l || fp.active || fp.K!=1 || fp.n || fp.done || fp.next)
      { *why=tail;return 0; }
  } else {
    if (!p.reserved || !p.at_anchor || !on_l || !fp.active || fp.K!=2 || fp.n!=1 ||
        fp.next!=1 || fp.done!=1 || fp.ord[0]!=x.ordinal) { *why=tail;return 0; }
  }
  // K1 has no active cut. K2 has consumed its sole planned cut and switched to L.
  // AtCandidate() can increment cand but cannot start another command buffer.
  const uint64_t token=(uint64_t(x.seq)<<32)|active;
  if (!Token(token,previous)) { *why=changed;return 0; }
  *why=ok;return token;
}
}
#endif
