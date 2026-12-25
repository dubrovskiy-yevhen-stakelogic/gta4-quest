// The title's own pause menu (rules and guest state: quest/xr/quest_pause_menu.h). sub_82152F30 the list's
//   back handler: a queued LB / RB leaves the list through it (ForceEvent) sub_82252DA8 starts an alpha ramp:
//   the lists of a tab are shown at once
// Live properties (read once a second while the menu is up):
//   debug.gta4.pause_tab_queue 0   LB / RB switch the page at once, also inside a list or during a transition
//   debug.gta4.pause_tab_channel 0 LB / RB rebuild the list that was built last instead of the main list
//   debug.gta4.pause_list_fade 1   the title's fade of the lists
//   debug.gta4.pause_log 0         no "GTA4Pause" lines (one per change of the menu's state, one every 5 s)
#include "gta4_vr_pause_menu.h"

#include <android/log.h>
#include <sys/system_properties.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>

#include "gta4_init.h"
#include "quest_pause_menu.h"

namespace {

namespace pm = quest_pause_menu;

pm::TabQueue g_tabs;
pm::HiddenWatch g_hidden;
bool g_leave_list = false;  // the next back handler sees the back event
bool g_in_back = false;     // ... and is running

struct Settings {
  bool queue = true, main_channel = true, fade = false, log = true;
};
Settings g_settings;

struct Counters {
  std::atomic<uint32_t> built[5] = {}, drawn[5] = {};
  uint32_t polls = 0, foreign_channel = 0, fades = 0, fades_skipped = 0;
};
Counters g_count;
bool g_reported = false;  // the menu has been up since the last poll without it

int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}
uint8_t U8(const uint8_t* base, uint32_t address) { return base[address]; }
uint32_t U32(const uint8_t* base, uint32_t address) {
  uint32_t value;
  std::memcpy(&value, base + address, 4);
  return __builtin_bswap32(value);
}

bool PropIs(const char* name, char digit) {
  char text[PROP_VALUE_MAX] = {};
  return __system_property_get(name, text) > 0 && text[0] == digit;
}
void ReadSettings(int64_t now) {
  static int64_t next = 0;
  if (now < next) return;
  next = now + 1000;
  g_settings.queue = !PropIs("debug.gta4.pause_tab_queue", '0');
  g_settings.main_channel = !PropIs("debug.gta4.pause_tab_channel", '0');
  g_settings.fade = PropIs("debug.gta4.pause_list_fade", '1');
  g_settings.log = !PropIs("debug.gta4.pause_log", '0');
}

struct List {
  bool active = false, focus = false;
  uint32_t rows = 0, selected = 0, alpha = 0;
  int marked = -1;  // the first highlighted row
};
List ReadMainList(const uint8_t* base) {
  List list;
  const uint32_t index = U32(base, pm::kChannelWidget + 4 * pm::kMainListChannel);
  if (index >= pm::kWidgets || !U8(base, pm::kWidgetActive + index)) return list;
  const uint32_t widget = U32(base, pm::kWidgetPointers + 4 * index);
  if (widget < 0x10000u || widget >= 0xF0000000u) return list;
  list.active = true;
  list.focus = U8(base, widget + pm::kInputFocus) != 0;
  list.rows = U32(base, widget + pm::kRowCount);
  list.selected = U32(base, widget + pm::kSelected);
  list.alpha = U8(base, widget + pm::kListAlpha);
  for (uint32_t row = 0; row < pm::kMaxRows && list.marked < 0; ++row)
    if (U8(base, widget + pm::kRowMark + row)) list.marked = int(row);
  return list;
}

struct State {  // what a change line is about
  uint32_t screen = 0, focus = 0, transition = 0, dialog = 0, selected = 0, rows = 0;
  int marked = -1;
  bool tab_mode = false, list_focus = false, active = false;
  bool operator==(const State&) const = default;
};

void Report(const uint8_t* base, const pm::Facts& facts, const List& list, int64_t now) {
  static State last;
  static int64_t next = 0, window = 0;
  static uint32_t lines = 0;
  const State state{U32(base, pm::kScreen), U32(base, pm::kFocusTab), facts.transition, facts.dialog, list.selected,
                    list.rows, list.marked, facts.tab_mode, list.focus, list.active};
  const uint32_t fade = pm::kFades + pm::kFadeStride;
  if (g_hidden.Step(facts, state.screen, list.rows, list.alpha, now)) {
    __android_log_print(ANDROID_LOG_WARN, "GTA4Pause",
                        "LIST HIDDEN: page %u rows %u alpha %u | fade on %d %u/%u ms value %u | dialog %u", state.screen,
                        list.rows, list.alpha, U8(base, fade), U32(base, fade + 4), U32(base, fade + 8),
                        U8(base, fade + 16), facts.dialog);
  }
  if (now - window >= 1000) {
    window = now;
    lines = 0;
  }
  if ((!g_reported || !(state == last)) && lines < 20) {
    ++lines;
    __android_log_print(ANDROID_LOG_WARN, "GTA4Pause",
                        "page %u tab %u mode %s tr %u dialog %u | list %s rows %u selected %u marked %d alpha %u",
                        state.screen, state.focus, state.tab_mode ? "TABS" : state.list_focus ? "LIST" : "-",
                        state.transition, state.dialog, state.active ? "on" : "OFF", state.rows, state.selected,
                        state.marked, list.alpha);
  }
  last = state;
  if (!g_reported) next = now + 5000;
  g_reported = true;
  if (now < next) return;
  next = now + 5000;
  const auto take = [](std::atomic<uint32_t>& v) { return v.exchange(0, std::memory_order_relaxed); };
  const uint32_t drawn = take(g_count.drawn[0]), built = take(g_count.built[0]);
  uint32_t other_drawn = 0, other_built = 0;
  for (int i = 1; i < 5; ++i) other_drawn += take(g_count.drawn[i]), other_built += take(g_count.built[i]);
  __android_log_print(
      ANDROID_LOG_WARN, "GTA4Pause",
      "5 s: polls %u | main list built %u drawn %u, other lists built %u drawn %u | LB/RB presses %u switches %u waits %u "
      "left list %u dropped %u, foreign channel %u | fades %u shown at once %u | hidden %u | queue %d channel %d fade %d",
      g_count.polls, built, drawn, other_built, other_drawn, g_tabs.presses, g_tabs.switches, g_tabs.waits, g_tabs.leaves,
      g_tabs.dropped, g_count.foreign_channel, g_count.fades, g_count.fades_skipped, g_hidden.count,
      int(g_settings.queue), int(g_settings.main_channel), int(g_settings.fade));
  g_count.polls = 0;
}

pm::Facts ReadMenu(const uint8_t* base) {  // the menu is up
  const int64_t now = NowMs();
  ReadSettings(now);
  ++g_count.polls;
  const List list = ReadMainList(base);
  pm::Facts facts;
  facts.visible = true;
  facts.tab_mode = U8(base, pm::kFrontend) != 0;
  facts.transition = U32(base, pm::kTransition);
  facts.dialog = U32(base, pm::kDialog);
  if (g_settings.log) Report(base, facts, list, now);
  return facts;
}

}  // namespace

namespace gta4_quest_pause_menu {

void PollElsewhere(uint8_t* base) {
  g_tabs.Reset();
  g_leave_list = false;
  if (U8(base, pm::kPauseVisible)) ReadMenu(base);
  else g_reported = false;
}

bool PollTabs(uint8_t* base, int press, int* direction) {
  const pm::Facts facts = ReadMenu(base);
  if (!g_settings.queue) {
    g_tabs.Reset();
    g_leave_list = false;
    *direction = press;
    return press != 0;
  }
  switch (g_tabs.Step(press, facts, direction)) {
    case pm::Act::kSwitch:
      g_leave_list = false;
      return true;
    case pm::Act::kLeaveList:
      g_leave_list = true;
      return false;
    case pm::Act::kNone:
      if (!g_tabs.pending) g_leave_list = false;
      return false;
  }
  return false;
}

uint32_t TabChannel(uint32_t last) {
  if (last != pm::kMainListChannel) ++g_count.foreign_channel;
  return g_settings.main_channel ? pm::kMainListChannel : last;
}

void TabSwitched(uint8_t* base) {
  if (!g_settings.fade && U32(base, pm::kScreen) != pm::kMapScreen) base[pm::kFades + pm::kFadeStride] = 0;
}

bool ForceEvent(uint32_t event) { return g_in_back && event == pm::kBackEvent; }

void NoteListBuilt(uint32_t channel) {
  if (channel < 5) g_count.built[channel].fetch_add(1, std::memory_order_relaxed);
}
void NoteListDrawn(uint32_t channel) {
  if (channel < 5) g_count.drawn[channel].fetch_add(1, std::memory_order_relaxed);
}

}  // namespace gta4_quest_pause_menu

extern "C" void sub_82152F30(PPCContext& ctx, uint8_t* base) {
  g_in_back = g_leave_list;
  g_leave_list = false;
  __imp__sub_82152F30(ctx, base);
  g_in_back = false;
}

extern "C" void sub_82252DA8(PPCContext& ctx, uint8_t* base) {
  const uint32_t object = ctx.r3.u32;
  __imp__sub_82252DA8(ctx, base);
  if (!pm::FadeShownAtOnce(object, U32(base, pm::kScreen))) return;
  ++g_count.fades;
  if (g_settings.fade) return;
  base[object] = 0;  // no ramp: the list is drawn at full alpha
  ++g_count.fades_skipped;
}
