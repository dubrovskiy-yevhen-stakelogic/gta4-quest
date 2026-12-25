// TU8 native handlers, game thread only. Stream one request asynchronously.
// There is no teleport, removal of existing cars, or change to a save slot.
struct SpawnRequest {
  uint32_t model = 0, ped = 0;
  int64_t until = 0;
  const char* label = nullptr;
  bool boat = false, heli = false;
} g_spawn_vehicle;

void SpawnVehicleTick(PPCContext& ctx, uint8_t* base, const Player& p, int64_t now, const char* key, int option) {
  auto& req = g_spawn_vehicle;
  const auto finish = [&](std::string status) {
    if (req.model) Native(ctx, base, sub_82586AE0, {req.model}); // MARK_MODEL_AS_NO_LONGER_NEEDED
    req = {};
    quest_xr::menu::CheatDone(status);
  };
  if (key) {
    if (req.model) return quest_xr::menu::CheatDone("ALREADY LOADING");
    const auto* m = quest_spawn::Find(key, option);
    if (!m || !p.valid) return finish("PLAYER OR MODEL UNAVAILABLE");
    const uint32_t model = quest_spawn::Hash(m->id);
    if (!(Native(ctx, base, sub_82586B48, {model}) & 255u) ||
        !(Native(ctx, base, sub_82586C30, {model}) & 255u)) return finish("MODEL UNAVAILABLE");
    if (Native(ctx, base, sub_825D4CB0) & 255u) return finish("GO OUTSIDE FIRST");
    req = {model, p.ped, now + 10000, m->label, !std::strcmp(key, "spawn_boat"), !std::strcmp(key, "spawn_heli")};
    Native(ctx, base, sub_82586A30, {model}); // REQUEST_MODEL
    return quest_xr::menu::CheatDone(std::string("LOADING ") + m->label);
  }
  if (!p.valid || p.ped != req.ped || now > req.until) return finish("SPAWN CANCELLED");
  if (!(Native(ctx, base, sub_82586AA0, {req.model}) & 255u)) return;
  if (Native(ctx, base, sub_825D4CB0) & 255u) return finish("GO OUTSIDE FIRST");

  const uint32_t xyz = Scratch(ctx, 16), hd = Scratch(ctx, 28), out = Scratch(ctx, 48);
  Native(ctx, base, N_GET_CHAR_COORDINATES, {p.ped, xyz, xyz + 4, xyz + 8});
  Native(ctx, base, N_GET_CHAR_HEADING, {p.ped, hd});
  const float px = LoadF(base + xyz), py = LoadF(base + xyz + 4), pz = LoadF(base + xyz + 8), heading = LoadF(base + hd);
  Native(ctx, base, sub_825D5820, {req.model, out, out + 16}); // GET_MODEL_DIMENSIONS: VM vector slots
  const uint8_t* v = base + FrameBase(ctx) + 48;
  const float w = std::max(std::abs(LoadF(v)), std::abs(LoadF(v + 16)));
  const float l = std::max(std::abs(LoadF(v + 4)), std::abs(LoadF(v + 20)));
  const float bottom = LoadF(v + 8), height = LoadF(v + 24) - bottom;
  if (!(w > .1f && w < 40.f && l > .2f && l < 60.f && height > .1f && height < 60.f) ||
      !std::isfinite(px + py + pz + heading)) return finish("INVALID VEHICLE BOUNDS");
  const float rad = heading * .01745329252f;
  const float sn = std::sin(rad), cs = std::cos(rad);
  const float width = req.heli ? std::max(w, 6.f) : w;
  const float dx = std::abs(cs) * width + std::abs(sn) * l;
  const float dy = std::abs(sn) * width + std::abs(cs) * l;
  const float margin = (Native(ctx, base, N_IS_CHAR_IN_ANY_CAR, {p.ped}) & 255u) ? 5.f : 2.f;
  for (float angle : {0.f, -1.57079633f, 1.57079633f, 3.14159265f, -.78539816f, .78539816f}) {
    const float xdir = -std::sin(rad + angle), ydir = std::cos(rad + angle);
    const float dist = std::min(dx / std::max(.01f, std::abs(xdir)), dy / std::max(.01f, std::abs(ydir))) + margin;
    const float x = px + xdir * dist, y = py + ydir * dist;
    Store32(base + out, 0);
    const bool ground = (Native(ctx, base, sub_825D51D0, {Bits(x), Bits(y), Bits(pz + 3.f), out}) & 255u) != 0;
    const float floor = LoadF(base + out);
    const bool water = (Native(ctx, base, sub_82574C40, {Bits(x), Bits(y), Bits(pz + 1.f), out}) & 255u) != 0;
    const float sea = LoadF(base + out);
    if (req.boat ? (!water || (ground && floor >= sea - .4f)) :
                   (!ground || std::abs(floor - pz) > 4.f || (water && sea > floor))) continue;
    const float z = req.boat ? sea : floor;
    if (!std::isfinite(z)) continue;
    // IS_AREA_OCCUPIED: try another direction without clearing traffic.
    if (Native(ctx, base, sub_825D3CB8, {Bits(x-dx), Bits(y-dy), Bits(z+.25f),
        Bits(x+dx), Bits(y+dy), Bits(z+height+.5f), 0u, 1u, 1u, 1u, 0u}) & 255u) continue;
    Store32(base + out, 0);
    Native(ctx, base, sub_8259EE78, {req.model, Bits(x), Bits(y), Bits(z + (req.boat ? .25f : .15f - bottom)), out, 1u});
    const uint32_t car = Load32(base + out);
    if (!car) return finish("VEHICLE CREATION FAILED");
    Native(ctx, base, sub_82598BF8, {car, Bits(heading)});
    if (!req.boat) Native(ctx, base, sub_82598C08, {car});
    Native(ctx, base, sub_82598FD8, {car, 1u}); // unlocked
    Native(ctx, base, sub_8259EF70, {out}); // ordinary world vehicle
    return finish(std::string("SPAWNED ") + req.label);
  }
  finish(req.boat ? "NEED OPEN WATER" : "NEED MORE OPEN SPACE");
}
