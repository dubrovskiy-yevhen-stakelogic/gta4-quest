// The title's own pause menu - the glue between the port's LB / RB tabs and the title (rules:
// quest/xr/quest_pause_menu.h, hooks and log: gta4_vr_pause_menu.cpp). All on the title's main thread.
#pragma once

#include <cstdint>

namespace gta4_quest_pause_menu {

// One pad poll. press: -1 LB, 1 RB, 0 none. True: switch the tab now, *direction = -1 / 1.
bool PollTabs(uint8_t* base, int press, int* direction);
// The same poll while there is no tab row: no menu, a page below a tab (the save list), the menu opening / closing.
void PollElsewhere(uint8_t* base);
// The channel whose rows a tab switch rebuilds; `last` = the channel of the last list that was built.
uint32_t TabChannel(uint32_t last);
// After the switch: the new list is at full alpha.
void TabSwitched(uint8_t* base);
// sub_8224FFC8: the back event, while a tab switch leaves the list.
bool ForceEvent(uint32_t event);
// Counters: a list was built / drawn for this channel.
void NoteListBuilt(uint32_t channel);
void NoteListDrawn(uint32_t channel);

}  // namespace gta4_quest_pause_menu
