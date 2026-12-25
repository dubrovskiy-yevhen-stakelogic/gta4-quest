#pragma once
#include "gta4_vr_drive_logic.h"

namespace gta4_vr_drive {
// SA Driving.cpp: chord in the steering plane, a seeded opposite end
// for one hand, 35 degree travel, 45 degree discontinuity guard. GTA IV
// uses right / forward / up vehicle coordinates. Pulling right steers right.
struct BikeBars {
  uint32_t vehicle = 0;
  unsigned held = 0, band = 0;
  float angle = 0, seed = 0, width = .60f, height = 0, throttle = 0;
  int lean = 0;
  V ref[2]{}, rx{}, ry{};
  static float Wrap(float a) { return std::remainder(a, kTwoPi); }
  float Step(uint32_t id, const V bars[2], const V pos[2], const float grip[2],
             unsigned valid, V x, V y, bool twist) {
    if (vehicle != id) { *this = {}; vehicle = id; }
    const unsigned prev = held;
    held = band = 0;
    for (int h=0; h<2; ++h) {
      unsigned bit = 1u << h;
      if (!(valid & bit)) continue;
      const float d = Length(pos[h] - bars[h]);
      if (d <= .23f) band |= bit;
      if (prev & bit ? d <= .58f && grip[h] >= .35f : d <= .23f && grip[h] >= .62f) held |= bit;
    }
    throttle = 0;
    if (!held) { lean = 0; return angle = 0; }
    if ((held & 2) && !(prev & 2)) { rx=x; ry=y; }
    if ((held & 2) && twist) {
      const float roll = std::atan2(Dot(ry,x) - Dot(rx,y), Dot(rx,x) + Dot(ry,y));
      if (std::isfinite(roll)) throttle = std::clamp((roll - 1.5f*kDeg)/(41.5f*kDeg), 0.f, 1.f);
    }
    if (prev != held) {
      width = std::clamp(Length(bars[1]-bars[0]), .35f, .95f);
      height = (pos[0].z + pos[1].z)*.5f;
      lean=0;
    }
    if (held == 3) {
      const float dz = (pos[0].z + pos[1].z)*.5f - height;
      if (!lean) lean = dz >= .20f ? -1 : dz <= -.20f ? 1 : 0;
      else if ((lean < 0 && dz <= .10f) || (lean > 0 && dz >= -.10f)) lean=0;
    }
    const int h = (held & 2) ? 1 : 0;
    const auto rebase = [&] {
      ref[h] = pos[h];
      seed = held == 3 ? Wrap(std::atan2(pos[0].y-pos[1].y, pos[1].x-pos[0].x) - angle) : angle;
    };
    if (prev != held) rebase();
    const V d = (pos[h]-ref[h]) * (h ? 1.f : -1.f);
    const float desired = held == 3 ? Wrap(std::atan2(pos[0].y-pos[1].y, pos[1].x-pos[0].x) - seed)
                                   : std::atan2(width*std::sin(seed)-d.y,width*std::cos(seed)+d.x);
    constexpr float limit = 35.f*kDeg;
    if (!std::isfinite(desired) || std::abs(Wrap(desired-angle)) > 45.f*kDeg) rebase();
    else {
      angle = std::clamp(desired,-limit,limit);
      if (angle != desired) rebase();
    }
    const float s = angle/limit;
    return std::copysign(std::max(0.f,std::abs(s)-.035f)/.965f,s);
  }
};
}  // namespace gta4_vr_drive
