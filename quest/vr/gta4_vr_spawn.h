#pragma once
#include <cmath>
#include <cstdint>
#include <string_view>
#include <vector>

namespace quest_spawn {
struct Model { const char* id; const char* label; };
struct Group { const char* key; const char* label; std::vector<Model> models; };
// All road, air and water models in the base TU8 vehicles.ide. The train
// entries use track and consist IDs and cannot go through CREATE_CAR.
inline const std::vector<Group>& Groups() {
  static const std::vector<Group> groups = {
    {"spawn_heli", "HELICOPTERS", {
      {"maverick", "MAVERICK"},
      {"annihilator", "ANNIHILATOR"},
      {"polmav", "POLICE MAVERICK"},
      {"tourmav", "TOUR MAVERICK"},
    }},
    {"spawn_bike", "MOTORCYCLES", {
      {"nrg900", "NRG 900"},
      {"sanchez", "SANCHEZ"},
      {"pcj", "PCJ 600"},
      {"bobber", "BOBBER"},
      {"hellfury", "HELLFURY"},
      {"zombieb", "ZOMBIE"},
      {"faggio", "FAGGIO"},
    }},
    {"spawn_boat", "BOATS", {
      {"dinghy", "DINGHY"},
      {"jetmax", "JETMAX"},
      {"marquis", "MARQUIS"},
      {"predator", "PREDATOR"},
      {"reefer", "REEFER"},
      {"squalo", "SQUALO"},
      {"tuga", "TUG"},
      {"tropic", "TROPIC"},
    }},
    {"spawn_sport", "SPORTS", {
      {"banshee", "BANSHEE"},
      {"comet", "COMET"},
      {"coquette", "COQUETTE"},
      {"feltzer", "FELTZER"},
      {"futo", "FUTO"},
      {"infernus", "INFERNUS"},
      {"sentinel", "SENTINEL"},
      {"sultan", "SULTAN"},
      {"sultanrs", "SULTAN RS"},
      {"supergt", "SUPERGT"},
      {"turismo", "TURISMO"},
      {"uranus", "URANUS"},
    }},
    {"spawn_sedan", "SEDANS", {
      {"admiral", "ADMIRAL"},
      {"chavos", "CHAVOS"},
      {"cognoscenti", "COGNOSCENTI"},
      {"df8", "DF8 90"},
      {"feroci", "FEROCI"},
      {"hakumai", "HAKUMAI"},
      {"intruder", "INTRUDER"},
      {"lokus", "LOKUS"},
      {"merit", "MERIT"},
      {"oracle", "ORACLE"},
      {"pinnacle", "PINNACLE"},
      {"pmp600", "PMP600"},
      {"premier", "PREMIER"},
      {"pres", "PRESIDENTE"},
      {"primo", "PRIMO"},
      {"schafter", "SCHAFTER"},
      {"vincent", "VINCENT"},
      {"washington", "WASHINGTON"},
      {"willard", "WILLARD"},
    }},
    {"spawn_classic", "CLASSICS", {
      {"buccaneer", "BUCCANEER"},
      {"dukes", "DUKES"},
      {"emperor", "EMPEROR"},
      {"emperor2", "EMPEROR RUSTY"},
      {"esperanto", "ESPERANTO"},
      {"faction", "FACTION"},
      {"fortune", "FORTUNE"},
      {"manana", "MANANA"},
      {"marbella", "MARBELLA"},
      {"peyote", "PEYOTE"},
      {"ruiner", "RUINER"},
      {"sabre", "SABRE"},
      {"sabre2", "SABRE RUSTY"},
      {"sabregt", "SABREGT"},
      {"stalion", "STALION"},
      {"vigero", "VIGERO"},
      {"vigero2", "VIGERO RUSTY"},
      {"virgo", "VIRGO"},
      {"voodoo", "VOODOO"},
    }},
    {"spawn_city", "COMPACT AND WAGON", {
      {"blista", "BLISTA COMPACT"},
      {"dilettante", "DILETTANTE"},
      {"ingot", "INGOT"},
      {"perennial", "PERENNIAL"},
      {"solair", "SOLAIR"},
      {"stratum", "STRATUM"},
    }},
    {"spawn_suv", "SUV AND PICKUP", {
      {"bobcat", "BOBCAT"},
      {"cavalcade", "CAVALCADE"},
      {"fxt", "CAVALCADE FXT"},
      {"habanero", "HABANERO"},
      {"huntley", "HUNTLEY"},
      {"landstalker", "LANDSTALKER"},
      {"patriot", "PATRIOT"},
      {"rancher", "RANCHER"},
      {"rebla", "REBLA"},
    }},
    {"spawn_van", "VANS", {
      {"burrito", "BURRITO"},
      {"burrito2", "BURRITO 2"},
      {"minivan", "MINIVAN"},
      {"moonbeam", "MOONBEAM"},
      {"pony", "PONY"},
      {"speedo", "SPEEDO"},
    }},
    {"spawn_truck", "TRUCKS", {
      {"benson", "BENSON"},
      {"biff", "BIFF"},
      {"boxville", "BOXVILLE"},
      {"flatbed", "FLATBED"},
      {"mule", "MULE"},
      {"packer", "PACKER"},
      {"phantom", "PHANTOM"},
      {"steed", "STEED"},
      {"stockade", "STOCKADE"},
      {"yankee", "YANKEE"},
    }},
    {"spawn_service", "PUBLIC AND SERVICE", {
      {"airtug", "AIRTUG"},
      {"bus", "BUS"},
      {"cabby", "CABBY"},
      {"e109", "CONTENDER"},
      {"feroci2", "FEROCI AIRPORT"},
      {"forklift", "FORKLIFT"},
      {"mrtasty", "MR TASTY"},
      {"perennial2", "PERENNIAL AIRPORT"},
      {"ripley", "RIPLEY"},
      {"rom", "ROMAN TAXI"},
      {"romero", "ROMERO HEARSE"},
      {"stretch", "STRETCH"},
      {"taxi", "TAXI"},
      {"taxi2", "TAXI 2"},
      {"trash", "TRASH"},
    }},
    {"spawn_emergency", "POLICE AND RESCUE", {
      {"ambulance", "AMBULANCE"},
      {"fbi", "FIB BUFFALO"},
      {"firetruk", "FIRE TRUCK"},
      {"noose", "NOOSE"},
      {"nstockade", "NOOSE STOCKADE"},
      {"police", "POLICE"},
      {"police2", "POLICE 2"},
      {"polpatriot", "POLICE PATRIOT"},
      {"pstockade", "POLICE STOCKADE"},
    }},
  };
  return groups;
}
inline const Model* Find(std::string_view key, int option) {
  for (auto& g : Groups())
    if (g.key == key && option >= 0 && option < int(g.models.size())) return &g.models[size_t(option)];
  return nullptr;
}
inline std::vector<const char*> Labels(size_t i) {
  std::vector<const char*> out;
  for (auto& m : Groups()[i].models) out.push_back(m.label);
  return out;
}
constexpr uint32_t Hash(std::string_view name) {
  uint32_t h = 0;
  for (unsigned char c : name) {
    h += c;
    h += h << 10;
    h ^= h >> 6;
  }
  h += h << 3;
  h ^= h >> 11;
  return h + (h << 15);
}
}  // namespace quest_spawn
