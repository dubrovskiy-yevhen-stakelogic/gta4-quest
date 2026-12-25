// Q3S CABIN (quest/cabin/q3s_cabin_logic.h): the state shared by the two title translation units -
// gta4_native_hooks.cpp (the census and the own-vehicle depth pre-pass, quest/cabin/q3s_cabin_title.inc) and
// gta4_transition_hooks.cpp (the draw-list executor sub_821BB2D0, which arms the thread flag for a phase-31 list).
//
// Off (debug.gta4.q3s_cabin unset / 0, the default): the executor pays one relaxed load per executed list, the G-buffer
// content builder one relaxed load per call, the draw / command hooks one thread-local bool test; nothing else runs.
#pragma once

#include <atomic>
#include <cstdint>

namespace quest_q3s_cabin {

inline std::atomic<uint32_t> g_mode{0};      // the property, latched at Present (0 off, 1 / 2 census, 3 - 5: logic.h)
inline thread_local bool t_g_scope = false;  // this thread executes a phase-31 draw list while the census is on
// Modes 4 / 5, while one of the own vehicle's two G commands executes (the Role of q3s_cabin_logic.h): 1 = the
// pre-pass copy (its draws go out colour-less or not at all), 2 = the main copy, 0 = everything else.
inline thread_local uint8_t t_pass = 0;

// Around one executed draw list (sub_821BB2D0), after gta4::gpu_pass::ScopedExecutedList decoded its phase.
class ExecScope {
 public:
  ExecScope(bool on, uint32_t phase) : on_(on) {
    if (!on_) return;
    saved_ = t_g_scope;
    t_g_scope = phase == 31;  // (kGBufferPhase)
  }
  ~ExecScope() {
    if (on_) t_g_scope = saved_;
  }
  ExecScope(const ExecScope&) = delete;
  ExecScope& operator=(const ExecScope&) = delete;

 private:
  bool on_ = false, saved_ = false;
};

}  // namespace quest_q3s_cabin
