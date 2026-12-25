// SWIM STROKES: what the other hooks need (gta4_vr_swim.cpp).
#pragma once

#include <cstdint>

struct PPCContext;

namespace gta4_vr_swim {
// The VR menu row SWIM STROKES (debug.gta4.vr_swim wins), re-read every 500 ms. Any thread.
bool Enabled();
// The stroke glide's level speed, m/s; 0 = none (or no swimming step for 200 ms). Any thread.
float GlideSpeed();
// DIVING: we hold the player under water (the game's swim state 5). Any thread.
bool Under();
// The player's task update in the water (sub_8243C668): the sea bed under him, 10 times a second.
void WaterUpdate(PPCContext& ctx, uint8_t* base, uint32_t ped);
}  // namespace gta4_vr_swim
