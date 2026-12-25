// Track C C-0 step 3 slice R0 (as built): the frame ACCESSORS of the re-base. Every production read of
// `current_frame_[i]`, of the PFT list `texture_commands[i]` and of a passed `commands[i]`
// (std::vector<NativeCommand*>) names what it needs:
//   Lite(i)  the planner record (NdCmdLite-backed fields only: a facade, see NdpLiteRef)
//   Cmd(i)   an old-path command (resolves, handoffs, present, markers, planner-owned post draws, diagnostics)
//   CmdC(i) a command on the gta4_quest_c carrier path (S1 / S2 live, the S2 walk, O-CL, O-CL-G, RC probes) View(i) a
//   draw a templated consumer reads (CmdView | NdpView from R4 / R5 on)
//   Id(i)    an item identity for an &command-keyed hook (compare-only: NdpId = const void*); since R1 the
//            compare-only hooks themselves are typed NdpId (the record-loop probe hooks, the R3 chain / BCR / gmem
//            role identities, n1_f2_walk_ / t4_), so an Id stores into them and they cannot be read as commands
//   Scr(i)   the B side of the O-NDP pixel facet: the step-4 scratch frame at the item index (O-G alt 4, O-SH)
// The list forms take the list first: Cmd(commands, i) is `commands[i]` (the element, a NativeCommand*), Id(list, i)
// is the element as an NdpId, Lite(list, i) the element as a `const NdpLiteRef*` (read with ->, like commands[i]->type).
//
// R0 SCOPE (C-0: every item is kCmd, item index = command index). Every accessor resolves to the very expression it
// replaces -- Cmd / CmdC / View / Scr (i) to `current_frame_[i]`, Id(i) to `&current_frame_[i]`, Lite(i) to
// `current_frame_[i]` seen through a facade -- branch-free, [[gnu::always_inline]], with:
//   - the operator[] overload (const or not) the old expression called;
//   - its exception specification: none for the frame (NativeOwnedCommands::operator[] is not noexcept: a noexcept
//     accessor would add a terminate scope the old call did not have), noexcept for a list form (std::vector's
//     operator[] is: the old `commands[i]` was a plain call, a non-noexcept accessor would make it an invoke);
//   - no class prvalue (no materialized temporary, so no lifetime cleanup: see NdpId).
// So with gta4_quest_ndp 0 every function keeps its IR PGO CFG hash (quest/ndp/tests/c0_pgo_check.py gen / use), its
// generated code (c0_pgo_check.py obj: the list forms are static, see below) and the inverse substitution of every
// accessor gives the base text back (quest/ndp/tests/c0_rebase_check.py (a)). The kind test of Cmd (C-1's must-zero
// ndp_cmd_on_draw) lives in the checked host build, not here (Q7).
//
// The RESTRICTED types make a misclassified site a compile error (c0_rebase_check.py (d)):
//   NdpLiteRef names only `type` -- the one NativeCommand member NdCmdLite carries as is (NdCmdLite::type). The
//     other NdCmdLite facts (PS / VS hash, texture mask and generations, target keys, write mask, blend0, primitive)
//     are derived through pipeline_state / textures / bytes, which a rename cannot restrict: a site that reads them
//     is not Lite in R0 and becomes a Lite read in R3 (core<LiteFrame>). `.lighting`, `.bytes`, `.pipeline_state`,...
//     through Lite(i) do not compile.
//   NdpId is `const void*`: `==` / `!=` against any command pointer or Id, a push into a std::vector<const void*>, a
//     `const void*` parameter. `*Id(i)`, `Id(i)->x` and an implicit store into a `const NativeCommand*` do not
//     compile. (Weaker than a class, which a hash-neutral rename cannot use: an explicit static_cast back to a typed
//     pointer and GNU void* arithmetic would compile.)
// std-only: included by graphics_system.h (whose class body stamps the members with NDP_VIEW_ACCESSORS) and by the
// host test quest/ndp/tests/ndp_view_tests.cpp.
#pragma once

#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <utility>

#if defined(__GNUC__) || defined(__clang__)
#define NDP_VIEW_INLINE [[gnu::always_inline]] inline
#else
#define NDP_VIEW_INLINE inline
#endif

namespace quest_ndp {

// The item identity: for a kCmd item the command's address, exactly the old `&command` value. C-1 tags a kDraw /
// kRunHead item as index | 1 << 63, which never equals a command address. Until R9 the storage is a plain `const
// void*` -- an alias, not a class: a class prvalue is materialized as a temporary, and its lifetime cleanup moves
// the landing-pad blocks of an EH scope, which changes the IR PGO edge CRC (c0_pgo_check.py gen caught that in the
// first build of R0: NdAfRunsBeforeDraw, the NdAfHeadIssue walk).
using NdpId = const void*;

// C-0 step 3 slice R1 (tag fixed): the Id of a kDraw / kRunHead item: its item index with the LOW bit set, (i << 1) |
// 1. A command address is even (NativeCommand is at least 8-aligned: the NDP_VIEW_ACCESSORS static_assert below),
// tagged or not, so a kDraw Id never equals a command address, and two items never share one (the encoding is injective
// for i < 2^63). Not the top bit: on arm64 Android 11+ (targetSdk 35, no allowNativeHeapPointerTagging=false) every
// heap pointer carries the 0xB4 pointer tag in its top byte (and MTE tags in bits 56-59), so bit 63 IS set on the
// Quest's command addresses (the `new Slab` of native_owned_commands.h; logged as b4000074124e4400). C-0 has no such
// item: until C-1 only the host oracles (ndp_items_tests R1, ndp_view_tests) call these (an inline function nothing
// calls emits no code).
inline constexpr std::uintptr_t kNdpIdDrawTag = 1;
inline NdpId NdpDrawId(size_t index) noexcept {
  return reinterpret_cast<NdpId>((static_cast<std::uintptr_t>(index) << 1) | kNdpIdDrawTag);
}
inline bool NdpIdIsDraw(NdpId id) noexcept { return (reinterpret_cast<std::uintptr_t>(id) & kNdpIdDrawTag) != 0; }
inline size_t NdpDrawIndex(NdpId id) noexcept { return size_t(reinterpret_cast<std::uintptr_t>(id) >> 1); }

// The planner record of an item (Lite): in C-0 a FACADE over the command -- a type that names only the
// NdCmdLite-backed members (`using C::type`). It is never an object: Lite(i) only changes the static type of the
// command reference, so `Lite(i).type` is the very load `current_frame_[i].type` was (the same address, the same
// declaring class for the access path), with no temporary. A read of any other member does not compile.
template <class C>
struct NdpLiteRef : private C {
  using C::type;
  NdpLiteRef() = delete;
  NdpLiteRef(const NdpLiteRef&) = delete;
  NdpLiteRef& operator=(const NdpLiteRef&) = delete;
  ~NdpLiteRef() = delete;
};

// A list form's list: a contiguous list of COMMAND pointers (texture_commands, the planners' `commands`): the element
// is a pointer that converts to `const C*` without an adjustment -- a NativeCommand*, never a std::vector<const void*>
// of identities or a VkCommandBuffer array (Lite(list, i) reinterpret_casts the element, so a list of anything else
// must not compile).
template <class L, class C>
inline constexpr bool kNdpViewIsList =
    std::is_pointer_v<std::remove_cv_t<std::remove_reference_t<decltype(std::declval<L&>()[0])>>> &&
    std::is_same_v<std::remove_cv_t<std::remove_pointer_t<std::remove_cv_t<std::remove_reference_t<
                       decltype(std::declval<L&>()[0])>>>>,
                   C>;

}  // namespace quest_ndp

// The members, stamped into the renderer's class body next to the frame (one [r0] line in graphics_system.h):
// `frame` is the frame member (current_frame_), `Command` its element type (NativeCommand). Each single-index form
// has a const and a non-const overload so the old expression's operator[] overload is the one called. The list forms
// are STATIC member templates (both): they never read `this`, and a call of a non-static member inside a `[&]` lambda
// odr-uses `this` -- the old `commands[i]` / `texture_commands[i]` did not, so a non-static list form added `this` to
// the closure (NdR3ChainPlanFrame's `dropped` lambda) or moved it earlier in the capture order (PrepareFrameTextures'
// r113_walk_prefetch lambda): a different closure layout and register allocation with the very same IR CFG hash. A
// static member named without an object captures nothing.
#define NDP_VIEW_ACCESSORS(frame, Command)                                                                           \
  struct NdpR3CmdFrame; /* [r3] C-0 R3: the Lite cores' CmdFrame, quest/ndp/ndp_r3_cmd.inc */              \
  struct NdpR4Check; /* [r4] C-0 R4: the C2-1 cores' instantiation, quest/ndp/ndp_r4_cmd.inc */             \
  template <class> friend struct NdpR4EnvT; /* [r4]: the cores' environment (ndp_r4_env.inc) */                 \
  /* [r4b] C-0 R4: the C2-1 recording cores, members over a view (quest/ndp/ndp_r4_rec.inc) */             \
  template <class NdpV, class NdpE, class NdpCb, class NdpP, class NdpS, class NdpR, class NdpT> /* [r4b] */         \
  bool NdpR4Bcds(NdpCb, const NdpV&, NdpE&, NdpP, uint32_t, uint32_t, uint32_t, uint32_t, NdpS, NdpR&, /* [r4b] */   \
                 const NdpT&); /* [r4b] */                                                                           \
  template <class NdpV, class NdpE, class NdpCb, class NdpT, class NdpR> /* [r4b] */                                 \
  bool NdpR4Rip(NdpCb, const NdpV&, NdpE&, uint32_t, uint32_t, const NdpT&, NdpR&); /* [r4b] */                      \
  template <class NdpV, class NdpT> /* [r4b] */                                                                      \
  auto NdpR4Godp(const NdpV&, uint32_t, const NdpT&, uint32_t = 0, bool = false, bool = false); /* [r4b] */          \
  template <class NdpV, class NdpK> /* [r4b] */                                                                      \
  bool NdpR4Rsi(const NdpV&, NdpK&, bool, uint32_t, uint64_t&); /* [r4b] */                                          \
  template <class NdpV, class NdpCb, class NdpR, class NdpA> /* [r4b] */                                             \
  bool NdpR4Quvs(NdpCb, const NdpV&, uint32_t, NdpR&, NdpA&); /* [r4b] */                                            \
  NDP_VIEW_INLINE decltype(auto) Cmd(size_t i) { return frame[i]; }                                                  \
  NDP_VIEW_INLINE decltype(auto) Cmd(size_t i) const { return frame[i]; }                                            \
  NDP_VIEW_INLINE decltype(auto) CmdC(size_t i) { return frame[i]; }                                                 \
  NDP_VIEW_INLINE decltype(auto) CmdC(size_t i) const { return frame[i]; }                                           \
  NDP_VIEW_INLINE decltype(auto) View(size_t i) { return frame[i]; }                                                 \
  NDP_VIEW_INLINE decltype(auto) View(size_t i) const { return frame[i]; }                                           \
  NDP_VIEW_INLINE decltype(auto) Scr(size_t i) { return frame[i]; }                                                  \
  NDP_VIEW_INLINE decltype(auto) Scr(size_t i) const { return frame[i]; }                                            \
  NDP_VIEW_INLINE const ::quest_ndp::NdpLiteRef<Command>& Lite(size_t i) {                                           \
    return reinterpret_cast<const ::quest_ndp::NdpLiteRef<Command>&>(frame[i]);                                     \
  }                                                                                                                  \
  NDP_VIEW_INLINE const ::quest_ndp::NdpLiteRef<Command>& Lite(size_t i) const {                                     \
    return reinterpret_cast<const ::quest_ndp::NdpLiteRef<Command>&>(frame[i]);                                     \
  }                                                                                                                  \
  NDP_VIEW_INLINE ::quest_ndp::NdpId Id(size_t i) { return &frame[i]; }                                              \
  NDP_VIEW_INLINE ::quest_ndp::NdpId Id(size_t i) const { return &frame[i]; }                                        \
  template <class NdpL, class = std::enable_if_t<::quest_ndp::kNdpViewIsList<NdpL, Command>>>                        \
  NDP_VIEW_INLINE static decltype(auto) Cmd(NdpL& l, size_t i) noexcept(noexcept(l[i])) { return l[i]; }            \
  template <class NdpL, class = std::enable_if_t<::quest_ndp::kNdpViewIsList<NdpL, Command>>>                        \
  NDP_VIEW_INLINE static decltype(auto) CmdC(NdpL& l, size_t i) noexcept(noexcept(l[i])) { return l[i]; }           \
  template <class NdpL, class = std::enable_if_t<::quest_ndp::kNdpViewIsList<NdpL, Command>>>                        \
  NDP_VIEW_INLINE static decltype(auto) View(NdpL& l, size_t i) noexcept(noexcept(l[i])) { return l[i]; }           \
  template <class NdpL, class = std::enable_if_t<::quest_ndp::kNdpViewIsList<NdpL, Command>>>                        \
  NDP_VIEW_INLINE static const ::quest_ndp::NdpLiteRef<Command>* Lite(NdpL& l, size_t i) noexcept(noexcept(l[i])) { \
    return reinterpret_cast<const ::quest_ndp::NdpLiteRef<Command>*>(l[i]);                                         \
  }                                                                                                                  \
  template <class NdpL, class = std::enable_if_t<::quest_ndp::kNdpViewIsList<NdpL, Command>>>                        \
  NDP_VIEW_INLINE static ::quest_ndp::NdpId Id(NdpL& l, size_t i) noexcept(noexcept(l[i])) { return l[i]; }          \
  static_assert(alignof(Command) % 2 == 0, "The kDraw Id tag (bit 0) needs even command addresses");
