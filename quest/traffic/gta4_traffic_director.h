// TRAFFIC DIRECTOR (gta4_traffic_director.cpp): what the population hooks tell it.
#pragma once

// The random-car density the game just asked for (before the user's density scale) and that scale
// (gta4_population_hooks.cpp ScaleTraffic). The director derives the game's own full-density car count from it.
void GTA4_TrafficDirector_OnDensity(float requested, double user_scale);
