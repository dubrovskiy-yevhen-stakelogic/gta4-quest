// VR TIME CHEAT. Pure logic (no game memory, no natives) of the WORLD > SET GAME TIME cheat, of the TIME OF DAY
// (force_hour) weather fix and of the GTA4Time diagnostics; host-tested by quest/vr/tests/vr_time_tests.cpp (bash
// quest/vr/tests/run_vr_time_tests.sh).
//
// Changing the time must not make the game change the weather over and over. The game facts (TU8, generated code):
//   CClock words 0x82DF3918 second, 0x82DF391C minute, 0x82DF3920 minute OVERRIDE, 0x82DF3924 hour, 0x82DF3928 hour
//     OVERRIDE (-1 = none; FORCE_TIME_OF_DAY sub_8233C4F8 / RELEASE_TIME_OF_DAY sub_8233C510 write the two overrides).
//     The clock update sub_8233CA00 recomputes second = (timer - last advance) * 60 / ms-per-minute every frame: the
//     second runs 0..59 once per game minute (2 s real) whatever the overrides are.
//   CWeather::Update sub_8244A660 (single player): interp = (second / 60 + minute) / 60 with minute = the minute
//     OVERRIDE when it is not -1; when interp < the stored interp (0x82FEFD58) the weather steps: prev (0x82FEFD6C) =
//     next, next (0x82FEFD68) = the forced weather (0x82FEFD64) if >= 0, else the next entry of the 128-entry weather
//     list (index 0x82FEFD5C). With the real minute that happens once per game hour.
//   TIME OF DAY (force_hour, gta4_native_hooks.cpp QuestForceHour) pins hour override = H and minute override = 0, so
//     the weather sees interp = second / 3600: it falls back every game minute and the weather steps every game minute
//     (every 2 s real) through the list - the "crazy weather". Fix: the weather update sees the real minute while
//     force_hour owns the overrides (MinuteOverrideForWeather); the sky still uses H:00.
//   SET GAME TIME = SET_TIME_OF_DAY(h, 0) (sub_8257E6F0 -> sub_8233C8B8: hour, minute, second 0, no day change) once;
//     it drops interp to 0 = one weather step at once (prev = the old target). KeepWeather: the weather of the moment
//     is put back as prev = next (FORCE_WEATHER_NOW + RELEASE_WEATHER) and the stored interp set to the new clock's, so
//     the weather stays and the next step comes at the next full game hour (the game's normal schedule).
#pragma once

#include <algorithm>
#include <cstdint>
#include <deque>

namespace gta4_vr_time {

// ---- SET GAME TIME row: one option per hour (option index = the hour) -------------------------------------------------
constexpr int kHourOptions = 24;
inline const char* HourLabel(int option) {
  static const char* const kLabels[kHourOptions] = {"00:00", "01:00", "02:00", "03:00", "04:00", "05:00", "06:00", "07:00",
                                                    "08:00", "09:00", "10:00", "11:00", "12:00", "13:00", "14:00", "15:00",
                                                    "16:00", "17:00", "18:00", "19:00", "20:00", "21:00", "22:00", "23:00"};
  return kLabels[std::clamp(option, 0, kHourOptions - 1)];
}
inline int CheatHour(int option) { return std::clamp(option, 0, kHourOptions - 1); }

// ---- the game's weather interpolation (CWeather::Update) ----------------------------------------------------------
inline float WeatherInterp(int minute, int second) { return (float(second) / 60.0f + float(minute)) / 60.0f; }
// The minute CWeather::Update uses: the override when set, else the real minute.
inline int EffectiveMinute(int32_t minute_override, int minute) { return minute_override != -1 ? minute_override : minute; }
// The minute override the weather update is shown (the hook around sub_8244A660): while our force_hour owns the
// overrides and the fix is on, -1 (= the real minute: the game's hourly weather schedule); otherwise unchanged.
inline int32_t MinuteOverrideForWeather(int32_t current_override, bool force_hour_owned, bool fix_on) {
  return (force_hour_owned && fix_on) ? -1 : current_override;
}

// A model of the weather state CWeather::Update steps (tests; the device reads the same words for the diagnostics).
struct WeatherModel {
  int prev = 0, next = 0, forced = -1, list_index = 0;
  float interp = 0.0f;
  const int* list = nullptr;
  int list_len = 0;
  int steps = 0;
  // One update with the minute the game would use (EffectiveMinute) and the second.
  void Update(int minute_eff, int second) {
    const float now = WeatherInterp(minute_eff, second);
    if (now < interp) {
      prev = next;
      if (forced >= 0) {
        next = forced;
      } else {
        list_index = list_len > 0 ? (list_index + 1) % list_len : 0;
        next = list_len > 0 ? list[list_index] : next;
      }
      ++steps;
    }
    interp = now;
  }
  void ForceNow(int w) { prev = next = forced = w; }  // FORCE_WEATHER_NOW sub_8244A338
  void Release() { forced = -1; }                       // RELEASE_WEATHER sub_8244A3E0
  int Dominant() const { return interp < 0.5f ? prev : next; }  // GET_CURRENT_WEATHER sub_825D5048
};

// ---- SET GAME TIME plan --------------------------------------------------------------------------------------------
struct TimePlan {
  int hour = 0, minute = 0;
  bool reset_force_hour_row = false;  // the TIME OF DAY row held the sky: back to GAME CLOCK (saved)
  bool prop_holds_sky = false;        // debug.gta4.force_hour is set: it still pins the sky (a setprop, not ours)
  bool keep_weather = false;          // FORCE_WEATHER_NOW(keep_id) + RELEASE_WEATHER + interp = interp_after
  int keep_id = -1;
  float interp_after = 0.0f;
};
// menu_force_hour: the TIME OF DAY row (-1 GAME CLOCK); prop_force_hour_set: debug.gta4.force_hour non-empty;
// menu_weather: the WEATHER row (-1 GAME); forced_weather: the game's forced weather word (a script / our row);
// dominant: GET_CURRENT_WEATHER now (-1 unknown).
inline TimePlan PlanSetTime(int option, int menu_force_hour, bool prop_force_hour_set, int menu_weather,
                            int forced_weather, int dominant) {
  TimePlan p;
  p.hour = CheatHour(option);
  p.minute = 0;
  p.reset_force_hour_row = menu_force_hour >= 0;
  p.prop_holds_sky = prop_force_hour_set;
  // A forced weather (our WEATHER row or a mission's FORCE_WEATHER) already stays through the step: leave it alone.
  p.keep_weather = menu_weather < 0 && forced_weather < 0 && dominant >= 0 && dominant < 64;
  p.keep_id = p.keep_weather ? dominant : -1;
  p.interp_after = WeatherInterp(p.minute, 0);
  return p;
}

// ---- GTA4Time diagnostics: weather steps / changes in the last 60 s -------------------------------------------------
// Observe() at the cheats tick (20 Hz) with the weather words. A STEP = the schedule moved (interp fell back or the
// prev / next pair changed); a CHANGE = the dominant weather changed. Healthy: <= 1 step per minute (a game hour is
// 2 real minutes); the TIME OF DAY cascade: ~30 per minute.
class WeatherWatch {
 public:
  static constexpr int64_t kWindowMs = 60000;
  // Returns true when this sample is a step.
  bool Observe(int64_t now_ms, int prev, int next, float interp, int dominant) {
    bool step = false;
    if (have_) {
      step = interp < last_interp_ - 1e-4f || prev != last_prev_ || next != last_next_;
      if (step) steps_.push_back(now_ms), ++total_steps_;
      if (dominant != last_dominant_) changes_.push_back(now_ms), ++total_changes_;
    }
    have_ = true;
    last_prev_ = prev, last_next_ = next, last_interp_ = interp, last_dominant_ = dominant;
    Trim(now_ms);
    return step;
  }
  int StepsLastMinute(int64_t now_ms) { Trim(now_ms); return int(steps_.size()); }
  int ChangesLastMinute(int64_t now_ms) { Trim(now_ms); return int(changes_.size()); }
  int total_steps() const { return total_steps_; }
  int total_changes() const { return total_changes_; }

 private:
  void Trim(int64_t now_ms) {
    while (!steps_.empty() && now_ms - steps_.front() >= kWindowMs) steps_.pop_front();
    while (!changes_.empty() && now_ms - changes_.front() >= kWindowMs) changes_.pop_front();
  }
  bool have_ = false;
  int last_prev_ = 0, last_next_ = 0, last_dominant_ = 0;
  float last_interp_ = 0.0f;
  std::deque<int64_t> steps_, changes_;
  int total_steps_ = 0, total_changes_ = 0;
};

// The verdict the headset check applies to a GTA4Time line (quest/tools/vrtime/vrtime_judge.py, same threshold).
inline bool WeatherCalm(int steps_last_minute) { return steps_last_minute <= 2; }

}  // namespace gta4_vr_time
