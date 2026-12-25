// Lum native (gta4_quest_lum_native): the one instance of the renderer -> title feedback (quest/title/nd_lum_native.h,
// Feedback). Built into rexui (librexruntime), which both libmain (the title hooks, gta4_presentation_hooks.cpp) and
// the renderer plugin rexgpu-gta4-native (quest/lum/lum_native.inc) link; the plugin is built with hidden visibility,
// so an inline variable in the header would be one copy per .so (the title would never see ready / blocked / refused).
// Same pattern as quest/lean/lean_state_shared.cpp.

#include "../title/nd_lum_native.h"

namespace quest_lum_native {

namespace {
Feedback g_shared_feedback;
}  // namespace

Feedback& SharedFeedback() { return g_shared_feedback; }

}  // namespace quest_lum_native
