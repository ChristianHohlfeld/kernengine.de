// Editor hit data and rendering batches for generated cities. No new gameplay API.
#pragma once
#include "kern/game/geometry.h"

namespace kern { struct PickHit; class Renderer; }
namespace kern::game {
class GameWorld;

// Source order is deterministic for a given layout. Zero means no city part.
enum class CityPart : u32 { building, road, pavement, tree };
constexpr u32 city_part(CityPart kind, u32 index) { return 1 + 4 * index + static_cast<u32>(kind); }

struct CityBatch {
  MeshData mesh;
  std::vector<u32> parts;  // one per triangle (welding preserves triangle order)
  CityPart kind;
  std::string preset;
};

struct CityRenderGeometry : CityGeometry {
  std::vector<std::vector<u32>> building_sources, road_sources;
  std::vector<u32> tree_parts;  // one per remaining instance, shared by trunk and crown
};

u32 make_leaf_texture(Renderer& renderer);
void build_foliage(CityRenderGeometry& geo);
bool build_city_render(const CityComponent& city, CityRenderGeometry& out);
std::vector<CityBatch> city_batches(const CityComponent& city, CityRenderGeometry& geo);

struct CityPicking {
  static u32 part_at(const GameWorld& world, const PickHit& hit);
};
}  // namespace kern::game
