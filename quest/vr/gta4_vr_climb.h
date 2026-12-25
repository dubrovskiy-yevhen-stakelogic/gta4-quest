// CLIMB BY HAND: ledges out of the water and ladders with the VR hands (gta4_vr_climb.cpp).
#pragma once

#include <cstdint>

struct PPCContext;

namespace gta4_vr_climb {
// debug.gta4.vr_climb_probe 1: true once a second for a log line of live guest fields; *next = the caller's own clock.
bool Probe(int64_t* next);
// The player's task update in the water, around the game's own (gta4_vr_swim.cpp, sub_8243C668): a hand at an edge or a
// ladder. The state of the action records it faked for this one call.
struct WaterPress {
  uint32_t record = 0, kept = 0;
};
WaterPress WaterBefore(PPCContext& ctx, uint8_t* base, uint32_t ped);
void WaterAfter(uint8_t* base, const WaterPress& press);
// A hand holds an edge in the water: no strokes, no sinking. Any thread.
bool Holding();
// The arms are the player's although a climbing task runs (idle on a ladder with a hand on it). Any thread.
bool HandsFree();
}  // namespace gta4_vr_climb
