// Stereo entry points for code without Vulkan headers (game hooks in libmain).
#pragma once

namespace quest_stereo {

// Guest render thread, Scene->GBuffer phase: the scene viewport's projection
// (grcViewport+0x1C0, 16 row-major floats, RAGE row-vector convention). The
// right-eye clip correction is built from it.
__attribute__((visibility("default"))) void SetSceneProjection(const float projection[16]);

}  // namespace quest_stereo
