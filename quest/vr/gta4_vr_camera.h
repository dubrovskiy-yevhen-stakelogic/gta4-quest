// State of the head-driven game camera for other game hooks.
#pragma once

#include <optional>

namespace gta4_quest_vr {

// Aspect (tan half-width / tan half-height) of the VR render frustum while the
// head-driven camera owns the screen projection; empty otherwise. The aspect
// hooks (gta4_aspect_hooks.cpp CameraAspect) return it for the screen camera.
std::optional<double> CameraAspect();

}  // namespace gta4_quest_vr
