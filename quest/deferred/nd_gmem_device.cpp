// R9 prerequisite: VkDevice switches of gta4_quest_nd_gmem_flags (see nd_gmem_device.h). Built
// into rexui next to vulkan_device.cpp (glue/rexglue-sdk-main/src/ui/CMakeLists.txt).
#include "nd_gmem_device.h"

#include <atomic>
#include <cstdlib>

#if defined(__ANDROID__)
#include <sys/system_properties.h>
#endif

#include <rex/cvar.h>
#include <rex/logging.h>

#include "../xr/quest_menu.h"  // dsys-default: the saved DIRECT PASSES row (SavedAtLaunch)

REXCVAR_DEFINE_UINT32(gta4_quest_nd_gmem_flags, 0, "UI/Vulkan",
                      "R9: VkDevice / image switches of the GMEM "
                      "topology, bit mask: 1 imagelessFramebuffer, 2 VK_KHR_push_descriptor, 4 "
                      "depthBounds, 8 INPUT_ATTACHMENT_BIT on the role images, 0x10 U3 pipeline "
                      "variants (gta4_quest_nd_gmem_probe 0x10), 0x20 / 0x40 R9 RP2 pipeline twins for "
                      "one / two subpasses (gta4_quest_nd_gmem, _oracle), 0x80 the feature "
                      "geometryShader (gta4_quest_gb_sysmem 0x10 geom trigger), 0x100 the Vulkan 1.2 "
                      "feature separateDepthStencilLayouts (N0 G2 debug flag; N2 per-aspect layouts). Needs "
                      "a relaunch; 0 = device as before")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);

namespace quest_nd {
namespace {
bool g_push_descriptor_enabled = false;  // set by vulkan_device.cpp's extension loop
std::atomic<uint32_t> g_gmem_flags{0};
}  // namespace

void GmemRequestExtensions(std::unordered_map<std::string, bool*>& requested) {
  g_push_descriptor_enabled = false;
  if (REXCVAR_GET(gta4_quest_nd_gmem_flags) & 0x2u)
    requested.emplace("VK_KHR_push_descriptor", &g_push_descriptor_enabled);
}

void GmemEnableFeatures(const VkPhysicalDeviceFeatures& supported, VkPhysicalDeviceFeatures& enabled,
                        const VkPhysicalDeviceVulkan12Features& supported_1_2,
                        VkPhysicalDeviceVulkan12Features& enabled_1_2, bool has_1_2) {
  uint32_t want = REXCVAR_GET(gta4_quest_nd_gmem_flags) & 0x1FFu;
#if defined(__ANDROID__)
  // test-only launch prop OR-ed into the cvar, so a device feature can be compared without changing args.txt.
  // Unset / empty = nothing (the shipped device). Read once, at device creation.
  {
    char text[PROP_VALUE_MAX] = {};
    if (__system_property_get("debug.gta4.nd_gmem_flags_or", text) > 0)
      want |= uint32_t(std::strtoul(text, nullptr, 0)) & 0x1FFu;
  }
#endif
  // dsys-default: the VR menu's DIRECT PASSES row (quest/xr/quest_menu.cpp, default ON) runs the geom Direct triggers
  // (gb_sysmem 16 / dsys 13 / hud_sysmem 3), which need geometryShader at device creation - before menu::Init exists.
  // Its SAVED value is read here (SavedAtLaunch; no file / no key = the row's default ON): ON ORs 0x80 in. It never
  // removes a bit the cvar / prop asked for; OFF leaves the device as before. The measurement tools pin the row OFF
  // (ghost_replay.sh) and give 0x80 through args where an arm needs it, as before.
  const bool menu_direct = quest_xr::menu::SavedAtLaunch("direct_passes", 1) == 1;
  if (menu_direct) want |= 0x80u;
  // 0x8 / 0x10 / 0x20 / 0x40 need nothing of the device (image usage, pipeline variants / twins).
  uint32_t got = want & (0x8u | 0x10u | 0x20u | 0x40u);
  if ((want & 0x1u) && has_1_2 && supported_1_2.imagelessFramebuffer) {
    enabled_1_2.imagelessFramebuffer = VK_TRUE;
    got |= 0x1u;
  }
  if ((want & 0x2u) && g_push_descriptor_enabled) got |= 0x2u;
  if ((want & 0x4u) && supported.depthBounds) {
    enabled.depthBounds = VK_TRUE;
    got |= 0x4u;
  }
  // GB-SYSMEM: geometryShader for the geom trigger's pipeline (stereo_tape.cpp ndsys; without it the
  // trigger refuses: geom_ref_dev). gta4_native creates its device without GPU emulation, so the
  // feature is otherwise off.
  if ((want & 0x80u) && supported.geometryShader) {
    enabled.geometryShader = VK_TRUE;
    got |= 0x80u;
  }
  // separateDepthStencilLayouts behind a debug flag. Nothing in the renderer uses the per-aspect layouts yet (N2
  // adds the tape's per-aspect tracking); the flag only proves the device accepts the feature next to the shipped
  // ones (the G2 probe itself is gmem_bench_r9.inc `g2`).
  if ((want & 0x100u) && has_1_2 && supported_1_2.separateDepthStencilLayouts) {
    enabled_1_2.separateDepthStencilLayouts = VK_TRUE;
    got |= 0x100u;
  }
  g_gmem_flags.store(got, std::memory_order_relaxed);
  if (want)
    REXLOG_WARN("gta4-quest-nd-gmem: device flags requested 0x{:X} in force 0x{:X} (imageless {} "
                "push_descriptor {} depthBounds {} input_attachment {} u3_variants {} rp2_twins {} "
                "rp2_twins2 {} geometryShader {} (supported {}) separateDepthStencilLayouts {} (supported {})) "
                "menu_direct_passes {}",
                want, got, (got & 1u) != 0, (got & 2u) != 0, (got & 4u) != 0, (got & 8u) != 0,
                (got & 0x10u) != 0, (got & 0x20u) != 0, (got & 0x40u) != 0, (got & 0x80u) != 0,
                supported.geometryShader != VK_FALSE, (got & 0x100u) != 0,
                has_1_2 && supported_1_2.separateDepthStencilLayouts != VK_FALSE, menu_direct);
}

uint32_t GmemDeviceFlags() { return g_gmem_flags.load(std::memory_order_relaxed); }
}  // namespace quest_nd
