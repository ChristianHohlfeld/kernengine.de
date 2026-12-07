// The streamed real city: vector tiles around the player are requested from the host (the browser
// fetches OpenFreeMap), decoded, extruded with Kern's BuildingBuilder / RoadBuilder, uploaded as
// chunk meshes - every stage in time slices, so loading never stalls a frame - and given static Box3D
// collision (one triangle-mesh shape per building) in the fixed steps of the world (collide), never
// by the clock. Tiles far behind are unloaded.
// Without map data the procedural stand-in town is built through the same pipeline.
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "kern/core/map.h"
#include "kern/geo/buildings.h"
#include "kern/geo/roads.h"
#include "kern/gfx/renderer.h"
#include "terrain.h"
#include "tiles.h"

namespace sc {

/// A drivable street centre line (traffic follows it on the right-hand side).
struct Lane {
  std::vector<Vec2> points;
  f32 width = 6;
  u64 tile = 0;
  bool alive = true;
};

struct StreamStats {
  u32 tiles_ready = 0, tiles_loading = 0, tiles_failed = 0, buildings = 0, colliders = 0, triangles = 0, meshes = 0;
  f64 last_slice_ms = 0;
  // the start's milestones in ms since start() (-1: not yet): requested / data arrived / decoded /
  // ground settled / built / collision around the player - where a slow start spends its time
  f64 t_request = -1, t_data = -1, t_decoded = -1, t_terrain = -1, t_built = -1, t_collision = -1;
  f64 work_ms = 0;  // streaming time spent so far (all slices)
  f64 worst_ms = 0; // longest slice of the last 2 s (a hitch shows here)
  const char* worst_step = "";  // the step that took longest in that slice (where a hitch comes from)
  f64 worst_step_ms = 0;
  u32 rebuilds = 0, relays = 0;  // building re-syncs and street layings so far
  u32 uploads = 0, upload_vertices = 0;  // meshes uploaded so far, their vertices (thousands)
};

class CityStream {
 public:
  CityStream();
  ~CityStream();

  /// Starts a world around lon/lat (origin of the local metres). `world` gets the static collision.
  /// `dem`: ask the host for real elevation (terrain.h), else flat ground.
  void start(kern::Renderer& renderer, kern::physics::World& world, f64 lon, f64 lat, bool dem = false);
  void clear();
  const kern::GeoProjector& projector() const { return proj_; }

  /// Requests, builds and unloads around `focus` for about `budget_ms`.
  void update(Vec3 focus, f64 budget_ms);

  // ---- what the map feed fetches (map_feed.h) ----
  /// Tiles to fetch now (each tile once).
  std::vector<TileKey> take_requests();
  /// Uncompressed MVT bytes of a requested tile (copied).
  void provide(const TileKey& key, kern::Span<const u8> bytes);
  void fail(const TileKey& key);
  /// No map service: the procedural stand-in town around the origin.
  void go_offline();
  bool offline() const { return offline_; }
  bool has_real_data() const { return real_tiles_ > 0; }
  /// True once what the player stands on is known: the ground under p settled and the streets that level it there
  /// (the stand-in town: built) - the game may put him down; its collision comes with collide().
  bool loaded_at(Vec3 p) const;
  /// True once the collision under p stands (loaded_at, the ground's tiles round p, the stand-in town's walls).
  bool ready_at(Vec3 p) const;
  /// Writes the city's collision into the physics world - the one place that does (update() never does: what the
  /// bodies collide with must not depend on the clock or the speed of the machine). The game calls it before every
  /// fixed step of its world, with the place of the body it moves: the ground under the focus is there before the
  /// step (Terrain::collide), one more ground tile per step, the set of buildings round the way ahead is picked anew
  /// at most every kNearSteps steps and built kNearPerStep buildings a step. `whole`: all of it at once (the start,
  /// before the first step).
  void collide(Vec3 focus, bool whole);
  static constexpr u32 kNearSteps = 60;    // 250 ms at the world's 240 Hz (world_building_collisions.mjs: 250 ms)
  static constexpr u32 kNearPerStep = 16;  // buildings of a new set a step (480 in 30 steps, an eighth of a second)

  // ---- gameplay queries ----
  const std::vector<Lane>& lanes() const { return lanes_; }
  /// A point on a drivable street within `radius` of `near` (heading along the street).
  bool street_point(Rng& rng, Vec3 near, f32 radius, Vec3& point, f32& heading) const;
  /// Ground height: the terrain's static surface (elevation, water basins, craters).
  f32 ground_height(f32 x, f32 y) const { return terrain_.height(x, y); }
  /// The ground (elevation tiles, water, craters, ground tiles): terrain.h.
  Terrain& terrain() { return terrain_; }
  const Terrain& terrain() const { return terrain_; }
  /// A second point that keeps ground collision under it (the pilot while his drone flies).
  Vec3 anchor;
  const StreamStats& stats() const { return stats_; }
  /// A building wall (one outline edge) as the facade marks see it (facade_marks.mjs wall index):
  /// start, unit direction, outward normal, length, base / top of the building, its seed.
  struct Wall { Vec2 a, dir, normal; f32 len = 0, base = 0, top = 0; u32 seed = 0, edge = 0; };
  /// Walls of loaded buildings whose outline comes within `r` of p.
  void walls_near(Vec2 p, f32 r, std::vector<Wall>& out) const;
  /// The building whose footprint contains p (-1: none); its outer ring, base and top.
  bool building_at(Vec2 p) const;
  /// The tiles whose ground is final, in a fixed order: their street furniture (tiles.h furnish)
  /// is features(tile).trees and .lamps; `furniture_serial` changes whenever that set does.
  void furniture(std::vector<u64>& tiles) const;
  u32 furniture_serial() const { return furniture_serial_; }
  /// Where the ground changed since the last call (a crater, a new elevation window): what stands
  /// on it is put on it again.
  void take_ground_changes(std::vector<kern::Vec4>& out) { out.insert(out.end(), ground_changes_.begin(), ground_changes_.end()); ground_changes_.clear(); }
  /// Where the player will be in a few seconds, relative to the focus (his velocity x 4 s, the
  /// game sets it): the drawn city and its streets are built along the way there, so nothing is
  /// missing where a fast car arrives.
  Vec3 view_lead;
  /// How many buildings are drawn at most (world_city_buildings.mjs MAX_FOOTPRINTS 2600).
  u32 building_budget = 2600;
  i32 ring = 1;  // tiles requested around the player's tile (1 = 3 x 3)
  /// MP host: the other players - the town is loaded around them too (ring `mate_ring`), so the
  /// host's traffic and people live there (the authority over the whole town: game_worldsync.cpp)
  std::vector<Vec3> extra_foci;
  i32 mate_ring = 1;
  bool training_offline = false;  // offline: the original's training level instead of the stand-in town

  // ---- street life and interiors (M3 life: life.h, interiors.h) ----
  /// A building or area of a built tile: tile hash + index (stable while the tile is loaded).
  /// `key` names an area for as long as its tile is loaded (two references to one area have one key).
  struct BuildingRef { u64 tile = 0; u32 index = 0; };
  struct AreaRef { u64 key = 0; u64 tile = 0; u32 index = 0; };
  /// The map features of a tile (of a tile that is not loaded: none).
  const MapFeatures& features(u64 tile) const;
  /// What a reference names, while its tile is loaded.
  const MapFeatures::Building& building(const BuildingRef& ref) const { return features(ref.tile).buildings[ref.index]; }
  const MapFeatures::Area& area(const AreaRef& ref) const { return features(ref.tile).areas[ref.index]; }
  /// Buildings of ready tiles whose outline's bounding box comes within `radius` of `p`.
  void buildings_near(Vec2 p, f32 radius, std::vector<BuildingRef>& out) const;
  /// Every built tile (their map features: the minimap, web/view.mjs).
  void ready_tiles(std::vector<u64>& out) const;
  /// Areas of a kind (meadows: grass) of ready tiles within `radius` of `p`.
  void areas_near(Vec2 p, f32 radius, AreaKind kind, std::vector<AreaRef>& out) const;
  /// Leaves one building out of the static collision (an entered interior brings its own); the
  /// tile's collision is rebuilt in time slices. `tile` 0 restores every building.
  void exclude_building(u64 tile, i32 index);
  /// True once the collision matches the last exclude_building() call.
  bool exclusion_done() const;

  // ---- destruction (destruction.h) ----
  /// Lowers a building to `new_top` (only ever lower; `leveled`: collapsed to its stump). One
  /// truth for everything that reads the building (drawing, collision, minimap, walls, interiors):
  /// its map feature. Its 160 m mesh chunk is rebuilt as a job and swapped in one step, its
  /// collider replaced alone. The damage outlives the tile (a re-streamed tile keeps it) until
  /// clear_damage().
  bool damage_building(u64 tile, u32 index, f32 new_top, bool leveled);
  /// Every building back to its full height (RESET).
  void clear_damage();
  u32 damaged_buildings() const { return static_cast<u32>(damage_.size()); }
  /// Counts every height a building lost (marks on the walls drop what hangs in the air: world_marks.cpp).
  u32 damage_serial() const { return damage_serial_; }
  /// Destruction sync (game_destruction_sync.cpp): one building's damage as it goes over the
  /// network - by its seed, the height above its base that is left, collapsed or not.
  struct DamageRec { u32 seed = 0; f32 height = 0; bool leveled = false; };
  /// Every damaged building (also those whose tile is not loaded here).
  void damage_list(std::vector<DamageRec>& out) const;
  /// The seeds whose damage changed since the last call (what this machine has to tell).
  std::vector<u32> take_damage_log() { return std::move(damage_log_); }
  bool damage_of(u32 seed, DamageRec& out) const;
  /// Merge damage from another machine: only ever lower (the lowest height anybody saw wins, so
  /// every machine ends at the same city whatever order the reports come in). A loaded building
  /// is lowered at once (drawing, collider), an unloaded one when its tile streams in. Returns
  /// whether anything changed. `log`: whether this change is ours to tell again (host relays).
  bool merge_damage(const std::vector<DamageRec>& list, bool log);

 private:
  u32 damage_serial_ = 0;
  u32 furniture_serial_ = 0;
  std::vector<kern::Vec4> ground_changes_;
  struct Tile;
  void request_around(Vec3 focus, i32 ring_of);
  void unload_far(Vec3 focus);
  kern::Vec4 ring_bounds(Vec3 focus, i32 r) const;
  bool work(Tile& t, f64 deadline);
  void finish_features(Tile& t);
  void upload(Tile& t, kern::GeoChunk& chunk, const kern::Material& material, bool walls);
  void remove(Tile& t);
  void feed_terrain(Tile& t);
  void begin_roads(Tile& t);
  void relay(const kern::Vec4& rect);
  // The original's working sets around the focus: the drawn buildings (world_city_buildings.mjs:
  // VISUAL_RADIUS_M 900, MAX_FOOTPRINTS 2600, MAX_VERTICES 96, re-synced after RESYNC_MOVE_M 140
  // or RESYNC_MS 2500) and the collision (world_building_collisions.mjs: RADIUS_M 340,
  // MAX_FOOTPRINTS 480, MAX_VERTICES 64), the streets (world_city_roads.mjs: RADIUS_M 720).
  struct NearCollision {
    kern::physics::Body body, old_body;
    Vec2 at{1e9f, 1e9f}, ahead{1e9f, 1e9f};
    u32 steps = 1000000;  // fixed steps since the last pick (collide)
    std::vector<std::pair<u64, u32>> list;
    std::vector<kern::physics::Shape> shapes;  // list[i]'s collider (destruction replaces one)
    std::size_t next = 0;
    bool building = false, dirty = true, built = false;
    std::vector<Vec3> mates_at;  // where the mates were at the last pick (MP host)
    u32 colliders = 0;
  };
  NearCollision near_;
  StreamStats ms_;          // the milestones (copied into stats_ every update)
  f64 start_ms_ = 0;
  f64 worst_ = 0, worst_at_ = 0;
  const char* worst_step_ = "";
  f64 worst_step_ms_ = 0;
  u32 rebuilds_ = 0, relays_ = 0, upload_count_ = 0;
  u64 upload_vertices_ = 0;
  void step_time(const char* name, f64 t0);
  Vec3 focus_{};
  Vec2 vis_at_{1e9f, 1e9f}, vis_ahead_{1e9f, 1e9f};
  f64 vis_ms_ = -1e9;
  void select_cells(Vec3 focus, bool force);
  void drop_cell(Tile& t, u64 cell);
  void update_collision(Vec3 focus, bool whole);
  bool build_near(bool whole);
  kern::physics::Shape building_shape(kern::physics::Body body, const MapFeatures::Building& b);
  // damage by building seed: the height above its base that is left, and whether it collapsed
  struct Damage { f32 height = 0; bool leveled = false; };
  kern::Map<u32, Damage> damage_;
  std::vector<u32> damage_log_;
  bool damage_quiet_ = false;  // merge_damage(.., false): not logged
  void begin_cells(Tile& t);
  bool finish_cells(Tile& t, f64 deadline);

  kern::Renderer* r_ = nullptr;
  kern::physics::World* world_ = nullptr;
  kern::GeoProjector proj_;
  TileKey origin_tile_;
  kern::Map<u64, std::unique_ptr<Tile>> tiles_;
  std::vector<TileKey> requests_;
  std::vector<Lane> lanes_;
  bool offline_ = false;
  u32 real_tiles_ = 0;
  StreamStats stats_;
  Terrain terrain_;
  std::vector<kern::Vec4> terrain_changes_;
  void recollide(Tile& t);
  u64 excl_tile_ = 0;  // the building left out of the collision (interiors)
  i32 excl_index_ = -1;
};

// A tile of the city as the stream holds it (here, where every file that has a CityStream sees it whole).
struct CityStream::Tile {
  enum class State : u8 { requested, decoding, terrain_wait, building, roads, areas, collision, ready, failed } state = State::requested;
  TileKey key;
  u32 tries = 0;       // failed requests so far
  f64 retry_ms = 0;    // when a failed tile is asked for again
  bool procedural = false;
  MapFeatures features;
  kern::FootprintStream footprints;
  kern::RoadStream roads;
  kern::BuildingBuilder buildings;
  kern::RoadBuilder road_builder;
  std::vector<u32> meshes;
  kern::physics::Body body;
  std::size_t collide_next = 0, upload_next = 0;
  u32 colliders = 0, triangles = 0;
  Vec2 center;
  // terrain: road and area meshes are re-laid when the ground under them changes (craters, water)
  kern::Vec4 bounds;  // the tile's square (x0, y0, x1, y1), set where the tile is made
  std::vector<u32> lay_meshes, old_lay;
  bool relay = false, relay_again = false;
  Vec2 roads_at{1e9f, 1e9f};  // where the streets were last laid around (REBUILD_MOVE_M 260)
  // the buildings' centres, and the buildings by chunk cell (160 m): the drawn city is made of
  // cells - each wanted cell is extruded once, off the frame, and stays until it is far behind
  std::vector<Vec2> cent;
  kern::Map<u64, std::vector<u32>> cell_items;
  kern::Set<u64> want_cells;                     // the cells to be drawn now (select_cells)
  kern::Map<u64, std::vector<u32>> cell_old;     // meshes a finished job replaces (go when its uploads are done)
  bool cell_uploading = false;
  // jobs off the frame thread (city_jobs.h): the tile's decoding, the drawn buildings' extrusion
  u32 tile_job = 0, build_job = 0;
  // destruction: the building chunk meshes by chunk cell; damaged cells are rebuilt alone
  kern::Map<u64, std::vector<u32>> cell_ids;
  kern::Set<u64> dirty_cells;
  std::vector<u64> job_cells;
  u32 cell_job = 0;
  std::vector<u8> built_bytes;        // the kBuildings job's output, read one chunk per step
  std::size_t built_at = 0;
  bool prepared = false;
  // interiors (M3 life): one building left out, the collision rebuilt beside the old body
  i32 skip = -1;
  kern::physics::Body old_body;
  bool recollide = false;
};


}  // namespace sc
