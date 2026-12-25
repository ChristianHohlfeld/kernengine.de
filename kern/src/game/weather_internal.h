// Internal storage for the four weather gameplay nodes. One field per world.
// The fixed step owns the simulation. Rendering only consumes its last state.
#pragma once
#include "kern/game/runtime.h"
#include "kern/game/blueprint_nodes.h"
#include <array>

namespace kern::game {

struct WeatherField {
  static constexpr int side = 24;
  struct Cell {
    Vec3 base, bend, velocity;
    f64 water = 0, snow = 0, depth = 0, cold = 0;
    f32 friction = 0, top = 0, pressure = 0;
    bool covered = false;
    physics::Shape shape;
  };
  enum Batch { soil, grass, film, pack, drops, flakes, count };
  struct Draw {
    u32 id = 0;
    MeshData mesh;
    Material material;
    std::vector<f32> transforms, tints;
    void add(const Mat4& m, Vec3 tint, f32 alpha = 1);
  };
  GameWorld& world;
  std::array<Cell, side * side> cells{};
  std::array<Draw, count> draws{};
  Vec3 center{}, wind{};
  f32 dx = 0, height = 0, dry = 0, wet = 0, packed = 0;
  f64 rain = 0, snowfall = 0, temperature = 0, heat = 0, evaporation = 0, elapsed = 0, balance_time = 0;
  physics::Body floor;
  std::vector<physics::ContactPoint> points;
  bool reverse = false;

  explicit WeatherField(GameWorld& w) : world(w) {}
  ~WeatherField();
  static WeatherField* get(GameWorld& w) { return w.weather_.get(); }
  static void clear(GameWorld& w) { w.weather_.reset(); }
  static void create(GameWorld& w, Vec3 center, f64 width, f64 grass_height, f64 rim, f64 dry, f64 wet, f64 packed);
  Cell* at(Vec3 p);
  bool sync(Cell& c);
  void balance(f64 dt);
  void tick(f32 dt);
  void contacts(f32 dt);
  void geometry();
  void present();
  void layers();
};

}  // namespace kern::game
