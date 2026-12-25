#pragma once
#include "gta4_aspect_policy.h"
#include <array>
#include <cstdint>
#include <optional>

struct PPCContext;
namespace gta4::aspect {
using GuestFunction = void (*)(PPCContext&, uint8_t*);
enum class UiRole {
  kNone,
  kFixed,
  kMenuBody,
  kMenuFooter,
  kRadar,
  kHelp,
  kComponent,
  kLoadingLabel
};
struct UiContext {
  Transform transform{};
  Extent render{};
  UiRole role = UiRole::kNone;
  bool active = false;
  uint64_t generation = 0;
  // HUD-HELP 1219 (quest/xr/quest_hud.h HudPart): the VR panel part this context lays out into its capture box (0 help,
  // 1 subtitles; -1 none). Copied with the context into deferred DCs, so their vertices are counted too.
  int vr_part = -1;
};
void Publish(Extent render, Extent output);
inline void PublishOutput(Extent render, Extent output) {
  Publish(render, output);
}
UiContext CurrentUi(uint8_t* base);
// Labels, sliders and hit regions share the current menu's authored divider.
UiContext MenuBodyUi(uint8_t* base);
UiContext RadarUi(uint8_t* base);
// Gameplay radar vertices are local to its privately laid-out viewport.
UiContext RadarLocalUi();
UiContext TextUi(const PPCContext& context, uint8_t* base);
class Scope {
 public:
  explicit Scope(UiRole role, Point anchor = {0.5, 0.5});
  explicit Scope(UiContext context);
  ~Scope();
  Scope(const Scope&) = delete;
  Scope& operator=(const Scope&) = delete;

 private:
  UiContext previous_;
};
class DcScope {
 public:
  DcScope(PPCContext& context, uint8_t* base);

 private:
  Scope scope_;
};
void FinalizeDc(uint8_t* base, uint32_t dc);
// quest/xr/quest_hud.h: VR menu HUD MODE = RDR1 (Android; elsewhere always false). Copies the mode, the capture box and
// the margin from quest_hud into the policy's VR radar atomics (RadarLayout reads them) and remembers a valid
// `authored` HUD_RADAR rectangle. True = the radar goes into the capture box.
bool VrRadarSync(const Rect* authored) noexcept;
// One gameplay radar pass (CopyTouchRadarViewport): 0 moved into the box (RDR1), 1 CLASSIC moved by the touch layout,
// 2 CLASSIC left at its authored rectangle (no presentation state: the cause of the radar off the visible view).
void NoteVrRadarPass(int kind, const Rect* shown) noexcept;
// VR-HUD3: the gameplay radar phase (sub_8239C468 post-hook, gta4_touch_coordinator.cpp) drew its map (`drew`) or
// not; `base` for the radar preference / DISPLAY_RADAR bytes (blips-only: no map quads to see).
void NoteVrRadarDrawn(bool drew, const uint8_t* base) noexcept;
// HUD-HELP 1219 (quest/xr/quest_hud.h): the help box's text origin `position` (x, y) and wrap edges `wrap` (left,
// right), the stack locals sub_82223CF8 passes to sub_821C31A8 from 0x8222438C (normalized HUD space, after the retail
// aspect conversion). With HELP TEXT PANEL on (Android, HUD MODE RDR1, not the theater) the current help context's
// transform becomes the capture box layout (quest_hud::FitHelp); nothing is written to the guest. False = left.
bool VrHelpPlace(uint8_t* base, uint32_t position, uint32_t wrap) noexcept;
// A DC built inside the help panel's context (gta4_help_trace_hooks.inc HelpConstructed): its colour at dc + `offset`
// gets alpha 0xFF (solid / window backgrounds only), so the panel shows no world pixels behind the text.
void VrHelpOpaqueDc(uint8_t* base, uint32_t dc, uint32_t offset) noexcept;
void PrepareViewport(PPCContext& context, uint8_t* base);
void DrawQuad(PPCContext& context, uint8_t* base, GuestFunction original, bool textured);
void DrawRadarSection(PPCContext& context, uint8_t* base, GuestFunction original);
void DrawWindow(PPCContext& context, uint8_t* base, GuestFunction original);
// Inverse-layout adjustment lets the two retail columns use additional horizontal room.
class FrontendLayoutScope {
 public:
  FrontendLayoutScope(PPCContext& context, uint8_t* base);
  ~FrontendLayoutScope();
  FrontendLayoutScope(const FrontendLayoutScope&) = delete;

 private:
  uint8_t* base_ = nullptr;
  std::array<uint32_t, 2> addresses_{}, originals_{}, replacements_{};
};
}  // namespace gta4::aspect
