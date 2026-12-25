// BAKE pilot step 2: the producer side of the lamp manifest (quest/bake/bake_producer.cpp).
#pragma once
#include <cstdint>

namespace quest_bake {
struct ProducerEntry;
uint32_t ProducerSeconds();                                 // gta4_quest_bake_producer (0 = off)
void ProducerNote(uint32_t frame, const ProducerEntry& e);  // one registrar call (collect + periodic flush)
}  // namespace quest_bake
