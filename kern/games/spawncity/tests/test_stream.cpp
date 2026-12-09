// City streaming: a requested tile arrives, is decoded, extruded, uploaded and given collision in
// time slices; a ray hits the roof at the building's height; far tiles unload; the stand-in town.
#include "../src/city_stream.h"
#include <cstdlib>
#include <ctime>

#include "kern/core/base.h"
#include "kern/test/test.h"
#include "world_util.h"

using namespace sc;

namespace {
// What this thread has computed so far (ms): what a slice costs the frame it runs in. The wall clock would count the
// time the machine ran something else as well - the tests run several at once, under sanitizers, on a machine they
// share (CI run 48319117447: a slice of 59 ms and of 66 ms by the clock, its slowest step 18 ms and 12 ms).
f64 thread_ms() {
  timespec t{};
  clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
  return static_cast<f64>(t.tv_sec) * 1000.0 + static_cast<f64>(t.tv_nsec) / 1e6;
}

std::vector<u8> sample_tile() {
  mvt::Writer w;
  w.begin_layer("building");
  mvt::Value h; h.kind = mvt::Value::Kind::number; h.n = 21;
  // a 40 x 40 tile-unit block (about 16 m) at the tile centre
  w.feature(mvt::GeomType::polygon, {{{2028, 2028}, {2068, 2028}, {2068, 2068}, {2028, 2068}}}, {{"render_height", h}}, 7);
  for (int i = 0; i < 400; ++i) {
    const f32 x = 200 + (i % 20) * 180.0f, y = 200 + (i / 20) * 180.0f;
    w.feature(mvt::GeomType::polygon, {{{x, y}, {x + 60, y}, {x + 60, y + 50}, {x, y + 50}}}, {}, 100 + i);
  }
  w.end_layer();
  w.begin_layer("transportation");
  mvt::Value cls; cls.kind = mvt::Value::Kind::string; cls.s = "secondary";
  w.feature(mvt::GeomType::line, {{{0, 2200}, {4096, 2200}}}, {{"class", cls}});
  w.end_layer();
  return w.bytes();
}
}  // namespace

KERN_TEST(stream_tile_pipeline) {
  kern::Renderer r;
  r.init(kern::RendererOptions{});
  kern::physics::World world;
  make_flat_world(world);
  CityStream city;
  const TileKey key = tile_at(kKonstanzLon, kKonstanzLat);
  f64 lon, lat;
  tile_lonlat(key, 0.5, 0.5, lon, lat);
  city.start(r, world, lon, lat);
  city.ring = 0;
  city.update({0, 0, 0}, 2);
  const std::vector<TileKey> req = city.take_requests();
  KERN_CHECK(req.size() == 1 && req[0] == key, "requests the player's tile (%zu asked)", req.size());
  const std::vector<u8> bytes = sample_tile();
  city.provide(key, bytes);
  int frames = 0;
  f64 worst = 0, worst_by_clock = 0;
  // ready_at is true at once (the game starts like the original); the tile builds in jobs
  auto built = [&] { return city.stats().t_built >= 0 && city.stats().t_collision >= 0; };
  const f64 give_up = kern::now_ms() + 60000;
  while (!built() && kern::now_ms() < give_up) {
    // (a slice is measured in what this thread computes - thread_ms; the clock beside it is said, not judged)
    const f64 t0 = thread_ms(), clock0 = kern::now_ms();
    city.update({0, 0, 0}, 3);
    city.collide({0, 0, 0}, false);   // (as the game's fixed step: the collision is written there alone)
    const f64 took = thread_ms() - t0, by_clock = kern::now_ms() - clock0;
    if (took > worst) {
      worst = took;
      worst_by_clock = by_clock;
      if (std::getenv("SC_VERBOSE")) std::printf("  frame %d took %.1f ms (%.1f ms by the clock)\n", frames, took, by_clock);
    }
    ++frames;
  }
  KERN_CHECK(city.ready_at({0, 0, 0}) && built(), "tile built after %d frames", frames);
  KERN_CHECK(frames > 1, "built over several frames (%d)", frames);
  KERN_CHECK(worst < 40, "no long frame (worst slice %.1f ms of this thread's time - %.1f ms by the clock; budget 3 ms; sanitizers on; slowest step %s %.1f ms)", worst,
             worst_by_clock, city.stats().worst_step, city.stats().worst_step_ms);
  // world_building_collisions.mjs: one collider for each of the nearest 480 buildings within 340 m
  // (the sample tile's 401 houses; the ones whose centre is within 340 m of the player)
  {
    std::vector<CityStream::BuildingRef> near;
    city.buildings_near({0, 0}, 340, near);
    u32 within = 0;
    for (const auto& b : near) {
      Vec2 c{};
      for (Vec2 q : city.building(b).rings[0]) c = c + q;
      c = c * (1.0f / static_cast<f32>(city.building(b).rings[0].size()));
      within += std::hypot(c.x, c.y) <= 340 ? 1 : 0;
    }
    KERN_CHECK(within > 0 && city.stats().colliders == std::min<u32>(within, 480), "a collider per building of the working set (%u of %u)", city.stats().colliders, within);
  }
  KERN_CHECK(city.stats().meshes >= 2, "building and road meshes (%u)", city.stats().meshes);
  KERN_CHECK(city.lanes().size() == 1, "one drivable lane");
  // The block in the middle: 21 m high.
  const RayResult hit = cast(world, {0, 0, 100}, {0, 0, -1}, 200, {});
  KERN_CHECK(hit.hit && std::fabs(hit.point.z - 21) < 0.05f, "roof at 21 m (hit %d z %.2f)", hit.hit, hit.point.z);
  // Walls stop a horizontal ray.
  const RayResult wall = cast(world, {-30, 0.5f, 5}, {1, 0, 0}, 60, {});
  KERN_CHECK(wall.hit && wall.normal.x < -0.9f, "wall facing west (hit %d n %.2f)", wall.hit, wall.normal.x);
  Rng rng{3};
  Vec3 p; f32 heading;
  KERN_CHECK(city.street_point(rng, {0, 0, 0}, 500, p, heading), "street point");
  // Moving far away unloads it.
  city.update({20000, 0, 0}, 1);
  for (u32 i = 0; i < 2 * CityStream::kNearSteps; ++i) city.collide({20000, 0, 0}, false);   // (a set being built is finished first: the steps of half a second)
  city.take_requests();
  KERN_CHECK(city.stats().colliders == 0 && city.stats().meshes == 0, "far tile unloaded (%u colliders)", city.stats().colliders);
}

KERN_TEST(stream_offline_town) {
  kern::Renderer r;
  r.init(kern::RendererOptions{});
  kern::physics::World world;
  make_flat_world(world);
  CityStream city;
  city.start(r, world, kKonstanzLon, kKonstanzLat);
  city.update({0, 0, 0}, 1);
  const TileKey key = tile_at(kKonstanzLon, kKonstanzLat);
  city.fail(key);  // one lost request: asked again, the real world is not given up
  KERN_CHECK(!city.offline(), "one failed request does not cost the real world");
  city.fail(key);
  city.fail(key);  // no map service: three times nothing
  KERN_CHECK(city.offline(), "falls back to the stand-in town");
  // Until it stands - bounded by the clock, as the tile above and the terrain (test_terrain.cpp), not by a number of
  // frames: the town is built in slices of milliseconds and its jobs run on threads - how many frames that takes is a
  // matter of the machine's speed. Its collision is written by the fixed steps alone (collide, here one a frame): what
  // is built is the same on every machine.
  int frames = 0;
  const f64 give_up = kern::now_ms() + 60000;
  while (!city.ready_at({0, 0, 0}) && kern::now_ms() < give_up) { city.update({0, 0, 0}, 4); city.collide({0, 0, 0}, false); ++frames; }
  KERN_CHECK(city.ready_at({0, 0, 0}), "stand-in town built (%d frames)", frames);
  KERN_CHECK(city.stats().colliders > 100, "with collision (%u)", city.stats().colliders);
  KERN_CHECK(!city.has_real_data(), "marked as not real map data");
}
