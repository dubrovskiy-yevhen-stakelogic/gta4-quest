/** * @file        ppc/vmx_estimate.h
 * @brief       VMX reciprocal estimates that treat a denormal input as zero by themselves
 *
 * On the Xbox 360 VMX always flushes denormals. The generated code models that with FPCR switches around the vector
 * operations, but those switches are inline assembly the compiler sees no connection to: it may move the (pure) vector
 * arithmetic to the other side of a switch. sub_826811D0 (buoyancy) did exactly that: a horizontal speed of 1e-20 m/s
 * gave a squared length of 1e-39, which was not flushed, 1 / sqrt = 3e19 passed the game's "== infinity" test for a
 * zero length, its square overflowed in the Newton step and the direction became NaN; the player's body, the camera and
 * the visibility scan followed and the game hung in the scan (falling into water at the docks).
 * Every normalise of the game has this shape, so the estimates zero a denormal input with integer operations, which do
 * not depend on the FPCR. Normal inputs, zeros, infinities and NaNs give the same bits as before.
 */
#pragma once

#include <simde/x86/sse4.1.h>

namespace rex::ppc {

inline simde__m128 FlushDenormalInput(simde__m128 x) noexcept {
  const simde__m128i bits = simde_mm_castps_si128(x);
  const simde__m128i sign = simde_mm_and_si128(bits, simde_mm_set1_epi32(int(0x80000000u)));
  const simde__m128i small = simde_mm_cmplt_epi32(simde_mm_and_si128(bits, simde_mm_set1_epi32(0x7FFFFFFF)),
                                                  simde_mm_set1_epi32(0x00800000));  // below the smallest normal
  return simde_mm_castsi128_ps(simde_mm_or_si128(simde_mm_andnot_si128(small, bits), sign));
}

inline simde__m128 Vrefp(simde__m128 x) noexcept {
  return simde_mm_div_ps(simde_mm_set1_ps(1), FlushDenormalInput(x));
}

inline simde__m128 Vrsqrtefp(simde__m128 x) noexcept {
  return simde_mm_div_ps(simde_mm_set1_ps(1), simde_mm_sqrt_ps(FlushDenormalInput(x)));
}

}  // namespace rex::ppc

#define REX_VREFP(x) ::rex::ppc::Vrefp(x)
#define REX_VRSQRTEFP(x) ::rex::ppc::Vrsqrtefp(x)
