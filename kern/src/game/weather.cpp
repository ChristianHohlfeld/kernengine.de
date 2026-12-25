// A shallow weather surface. SI units, water and snow mass per horizontal m².
// The snowpack carries cold content (J/m²) and bulk depth independently of mass.
#include "weather_internal.h"
#include "kern/core/dmath.h"
#include "kern/geo/primitives.h"
#include <algorithm>
#include <cmath>

namespace kern::game {

namespace {
constexpr f64 fusion = 334000, ice_heat = 2100;
constexpr f32 base_height = 0.04f;
f64 bounded(f64 x, f64 lo, f64 hi) { return std::isfinite(x) ? std::clamp(x, lo, hi) : lo; }
}  // namespace

namespace nodes {
void game_weather_field(GameWorld& w, Self, Vector center, Float width, Float grass, Float basin, Float dry, Float wet, Float packed) {
  WeatherField::create(w, center, width, grass, basin, dry, wet, packed);
}
void game_weather_set(GameWorld& w, Self, Vector wind, Float rain, Float snow, Float temperature, Float heat, Float evaporation) {
  auto* f = WeatherField::get(w);
  if (!f) return;
  f->wind = finite(wind) ? Vec3{clamp(wind.x, -40.f, 40.f), clamp(wind.y, -40.f, 40.f), 0} : Vec3{};
  f->rain = bounded(rain, 0, 1000);
  f->snowfall = bounded(snow, 0, 1000);
  f->temperature = bounded(temperature, -80, 0);
  f->heat = bounded(heat, 0, 5000);
  f->evaporation = bounded(evaporation, 0, 100);
}
SurfaceWeather game_weather_sample(GameWorld& w, Self, Vector point) {
  auto* f = WeatherField::get(w);
  const auto* c = f ? f->at(point) : nullptr;
  if (!c) return {};
  return {true, c->water, c->snow, c->depth, c->friction, c->bend, c->covered};
}
void game_weather_clear(GameWorld& w, Self) { WeatherField::clear(w); }
}  // namespace nodes

WeatherField::~WeatherField() {
  for (auto& draw : draws) if (draw.id) world.r_.remove(draw.id);
  if (floor.valid() && world.physics_.valid() && world.physics_.body_valid(floor)) world.physics_.destroy_body(floor);
}

void WeatherField::create(GameWorld& w, Vec3 center, f64 width, f64 grass_height, f64 rim, f64 dry, f64 wet, f64 packed) {
  if (!w.running() || !w.physics_.valid() || !finite(center) || !std::isfinite(width) || width <= 0 ||
      std::abs(center.x) > 10000 || std::abs(center.y) > 10000 || std::abs(center.z) > 10000) return;
  clear(w);
  auto field = std::make_unique<WeatherField>(w);
  auto& f = *field;
  f.center = center;
  f.dx = static_cast<f32>(bounded(width, 3, 48) / side);
  f.height = static_cast<f32>(bounded(grass_height, 0, 1));
  f.dry = static_cast<f32>(bounded(dry, 0, 3));
  f.wet = static_cast<f32>(bounded(wet, 0, 3));
  f.packed = static_cast<f32>(bounded(packed, 0, 3));
  const f32 rise = static_cast<f32>(bounded(rim, 0, 0.25));
  physics::BodySettings body;
  body.type = physics::BodyType::fixed;
  body.position = center;
  f.floor = w.physics_.create_body(body);
  if (!f.floor.valid()) return;
  for (int i = 0; i < side * side; ++i) {
    auto& c = f.cells[i];
    const f32 x = i % side + 0.5f - side * 0.5f, y = i / side + 0.5f - side * 0.5f;
    const f32 r = max_of(std::abs(x), std::abs(y)) / (side * 0.5f - 0.5f);
    c.base = center + Vec3{x * f.dx, y * f.dx, base_height + rise * r * r};
    // Static rain shadow. The field itself is ignored; moving bodies never permanently mask the sky.
    const Vec3 origin = c.base + Vec3{0, 0, 0.01f};
    auto hit = w.physics_.cast_ray(origin, {0, 0, 300}, {}, f.floor);
    if (hit.hit && w.physics_.body_type(hit.body) != physics::BodyType::fixed) {
      // A moving body may stand between the surface and a fixed roof.
      std::vector<physics::Body> skip{f.floor};
      do {
        skip.push_back(hit.body);
        hit = w.physics_.cast_ray_ignoring(origin, {0, 0, 300}, {skip.data(), skip.size()});
      } while (hit.hit && w.physics_.body_type(hit.body) != physics::BodyType::fixed);
    }
    c.covered = hit.hit;
    if (!f.sync(c)) return;
  }
  f.geometry();
  w.weather_ = std::move(field);
}

WeatherField::Cell* WeatherField::at(Vec3 p) {
  const f32 x = (p.x - center.x) / dx + side * 0.5f, y = (p.y - center.y) / dx + side * 0.5f;
  if (!(x >= 0 && x < side && y >= 0 && y < side)) return nullptr;
  return &cells[static_cast<int>(y) * side + static_cast<int>(x)];
}

bool WeatherField::sync(Cell& c) {
  const f32 top = c.base.z + static_cast<f32>(c.depth);
  const f32 mu = c.snow > 0 ? packed : dry + (wet - dry) * static_cast<f32>(std::min(c.water / 0.5, 1.0));
  // Avoid rebuilding a static shape for micrometres of new snow. Report the
  // friction actually sent to Box3D; reach the exact endpoints on drying/melt.
  if (c.shape.valid() && std::abs(c.top - top) < 0.002f && std::abs(mu - c.friction) < 0.02f &&
      !(c.depth == 0 && c.top != top) && !((mu == dry || mu == wet || mu == packed) && mu != c.friction)) return true;
  physics::ShapeSettings shape;
  const f32 thickness = top - center.z;
  shape.center = {c.base.x - center.x, c.base.y - center.y, thickness * 0.5f};
  shape.size = {dx, dx, thickness};
  shape.material.friction = mu;
  const auto next = world.physics_.create_shape(floor, shape);
  if (!next.valid()) return false;
  if (c.shape.valid()) world.physics_.destroy_shape(c.shape);
  c.shape = next;
  c.top = top;
  c.friction = mu;
  return true;
}

void WeatherField::balance(f64 dt) {
  for (auto& c : cells) {
    if (!c.covered) {
      const f64 incoming = snowfall * dt / 3600;
      c.snow += incoming;
      c.depth += incoming / 100;  // fresh bulk density, kg/m³
      c.cold += incoming * ice_heat * -temperature;
      c.water += rain * dt / 3600;
    }
    const f64 energy = heat * dt;
    const f64 warming = std::min(c.cold, energy);
    c.cold -= warming;
    if (c.snow > 0) {
      const f64 melt = std::min(c.snow, (energy - warming) / fusion);
      c.depth *= (c.snow - melt) / c.snow;
      c.snow -= melt;
      c.water += melt;
    }
    c.water -= std::min(c.water, evaporation * dt / 3600);
  }
  // Thin laminar films on bare ground. Every transfer is debited and credited
  // exactly once. Never cross hydrostatic equilibrium or empty the source twice.
  auto exchange = [&](Cell& a, Cell& b) {
    if (a.snow > 0 || b.snow > 0) return;
    const f64 delta = (a.base.z - b.base.z) + (a.water - b.water) / 1000;
    Cell& high = delta > 0 ? a : b;
    Cell& low = delta > 0 ? b : a;
    const f64 h = high.water / 1000;
    const f64 flow = 9.80665 * h * h * h * std::abs(delta) * dt / (3e-6 * dx * dx);
    const f64 m = std::min({high.water, std::abs(delta) * 500, flow * 1000});
    high.water -= m;
    low.water += m;
  };
  for (int k = 0; k < side * side; ++k) {
    const int i = reverse ? side * side - 1 - k : k;
    if (i % side + 1 < side) exchange(cells[i], cells[i + 1]);
    if (i + side < side * side) exchange(cells[i], cells[i + side]);
  }
  reverse = !reverse;
  for (auto& c : cells) sync(c);
}

void WeatherField::tick(f32 dt) {
  elapsed += dt;
  balance_time += dt;
  while (balance_time >= 0.1) { balance(0.1); balance_time -= 0.1; }
  if (height <= 0) return;
  // A rooted clump's two lateral degrees of freedom. Quadratic air drag,
  // implicit spring and damping. The root does not follow the camera.
  for (auto& c : cells) {
    const f32 free = max_of(0.f, height - static_cast<f32>(c.depth));
    if (free == 0) { c.bend = c.velocity = {}; continue; }
    const f32 phase = 2.4f * static_cast<f32>(elapsed) - c.base.x * 0.6f - c.base.y * 0.37f;
    const Vec3 local = wind * (0.8f + 0.2f * dm::sin(phase));
    const Vec3 relative = local - c.velocity;
    const f32 drag = 0.5f * 1.225f * 1.1f * 0.012f * free * length(relative);
    const f32 k = 0.35f, mass = 0.002f, damping = 0.024f;
    c.velocity = (c.velocity * mass + (local * drag - c.bend * k) * dt) /
                 (mass + dt * (damping + drag + dt * k));
    c.bend += c.velocity * dt;
    const f32 d = length(c.bend);
    if (d > free * 0.92f) { c.bend *= free * 0.92f / d; c.velocity = {}; }
  }
}

void WeatherField::contacts(f32 dt) {
  points.clear();
  world.physics_.contact_points(floor, points);
  for (const auto& p : points) {
    Cell* c = at(p.point);
    if (c && std::abs(p.normal.z) > 0.7f && p.step_impulse > 0)
      c->pressure += p.step_impulse / (dt * dx * dx);
  }
  for (auto& c : cells) {
    if (c.pressure <= 0) continue;
    // Effective pressure over a cell. Compaction changes volume, never ice mass.
    if (c.snow > 0 && c.pressure > 250) {
      c.depth = std::max(c.snow / 450, c.depth * dm::exp(-(c.pressure - 250.0) * dt / 20000.0));
    }
    c.pressure = 0;
  }
}

void WeatherField::Draw::add(const Mat4& m, Vec3 tint, f32 alpha) {
  transforms.insert(transforms.end(), m.m, m.m + 16);
  tints.insert(tints.end(), {tint.x, tint.y, tint.z, alpha});
}

void WeatherField::geometry() {
  draws[soil].mesh = primitives::box_on_ground({1, 1, 1});
  draws[pack].mesh = primitives::box_on_ground({1, 1, 1});
  draws[pack].material.roughness = 0.83f;
  auto& water = draws[film];
  water.mesh = primitives::plane(1, 1);
  water.material.roughness = 0.075f;
  water.material.alpha = AlphaMode::blend;
  water.material.cast_shadow = false;

  // One shared tapered, bent blade cluster. A different azimuth per instance.
  auto& blades = draws[grass];
  blades.material.double_sided = true;
  blades.material.roughness = 0.82f;
  Rng rng(0x482fec31u);
  for (int i = 0; i < 50; ++i) {
    const f32 yaw = rng.range(0, 6.283185f);
    const Vec3 right{dm::cos(yaw), dm::sin(yaw), 0}, normal{-right.y, right.x, 0};
    const Vec3 root{rng.range(-0.49f, 0.49f), rng.range(-0.49f, 0.49f), 0};
    const f32 h = rng.range(0.52f, 1.0f), lean = rng.range(-0.19f, 0.19f);
    const u32 first = blades.mesh.vertex_count();
    for (int j = 0; j <= 3; ++j) {
      const f32 t = j / 3.f;
      const Vec3 middle = root + normal * (t * t * lean) + Vec3{0, 0, h * t};
      const Vec3 n = normalize(normal + Vec3{0, 0, -2 * lean * t / h});
      const Vec3 color = Vec3{0.20f, 0.43f, 0.09f} + Vec3{0.42f, 0.44f, 0.18f} * t;
      for (int k : {-1, 1}) blades.mesh.push(middle + right * (k * (0.017f - 0.016f * t)), n, color, {(k + 1) * 0.5f, t});
      if (j) {
        const u32 a = first + 2 * (j - 1);
        blades.mesh.indices.insert(blades.mesh.indices.end(), {a, a + 2, a + 1, a + 1, a + 2, a + 3});
      }
    }
  }
  draws[drops].mesh = primitives::cylinder(1, 1, 5);
  draws[flakes].mesh = primitives::sphere(1, 6, 4);
  for (auto k : {drops, flakes}) {
    draws[k].material.alpha = AlphaMode::blend;
    draws[k].material.cast_shadow = false;
    draws[k].material.roughness = k == drops ? 0.12f : 0.8f;
  }
}

void WeatherField::layers() {
  for (auto& d : draws) if (d.id) world.r_.set_layers(d.id, world.layers_);
}

void WeatherField::present() {
  for (auto& d : draws) { d.transforms.clear(); d.tints.clear(); }
  Rng variation(0xb046e6u);
  for (const auto& c : cells) {
    const f32 damp = static_cast<f32>(std::min(c.water * 2, 1.0));
    const Vec3 ground = height > 0 ? Vec3{0.24f, 0.38f, 0.11f} : Vec3{0.36f, 0.34f, 0.32f};
    const f32 z = static_cast<f32>(c.depth);
    const Vec3 bottom{c.base.x, c.base.y, center.z};
    draws[soil].add(Mat4::trs(bottom, {}, {dx, dx, c.base.z - center.z}), ground * (1 - 0.36f * damp));
    if (z > 0.0001f) draws[pack].add(Mat4::trs(c.base, {}, {dx, dx, z}), {0.91f, 0.94f, 1});
    if (damp > 0 && !z) {
      const f32 level = max_of(0.0005f, static_cast<f32>(c.water * 0.001));
      draws[film].add(Mat4::trs(c.base + Vec3{0, 0, level}, {}, {dx, dx, 1}), {0.35f, 0.48f, 0.60f}, damp * 0.52f);
    }
    const f32 h = height - z;
    const Quat q = Quat::axis_angle({0, 0, 1}, variation.below(4) * 1.57079633f);
    const f32 tint = variation.range(0.73f, 1.0f);
    if (h > 0.002f) {
      Mat4 m = Mat4::trs(c.base + Vec3{0, 0, z}, q, {dx, dx, 1});
      m.m[8] = c.bend.x;
      m.m[9] = c.bend.y;
      m.m[10] = std::sqrt(max_of(1e-6f, h*h - dot(c.bend, c.bend)));
      draws[grass].add(m, Vec3{tint, tint, tint} * (1 - damp * 0.14f));
    }
  }
  // Sample visible particles from the flux. Their count never controls mass.
  // Terminal fall with horizontal advection, height above the local surface.
  for (auto k : {drops, flakes}) {
    const bool liquid = k == drops;
    const f64 rate = liquid ? rain : snowfall;
    if (rate <= 0) continue;
    const int amount = static_cast<int>(std::min(1800., 120 * std::sqrt(rate)));
    const f32 span = side * dx;
    Rng seq(liquid ? 11461 : 34687);
    auto wrap = [](f64 x) { return static_cast<f32>(x - std::floor(x)); };
    for (int i = 0; i < amount; ++i) {
      const f32 speed = liquid ? seq.range(5, 9) : seq.range(0.65f, 1.6f);
      const f32 z = wrap(seq.unit() - elapsed * speed / 8) * 8;
      const f32 drift = liquid ? 0.4f : 0.85f;
      const f32 x = (wrap(seq.unit() + elapsed * wind.x * drift / span) - 0.5f) * span;
      const f32 y = (wrap(seq.unit() + elapsed * wind.y * drift / span) - 0.5f) * span;
      Vec3 p = center + Vec3{x, y, z};
      Cell* c = at(p);
      if (!c || c->covered) continue;
      p.z += c->base.z - center.z + static_cast<f32>(c->depth);
      if (liquid) {
        Mat4 m = Mat4::trs(p, {}, {0.0025f, 0.0025f, speed / 80});
        m.m[8] = -wind.x * drift / 80;
        m.m[9] = -wind.y * drift / 80;
        draws[k].add(m, {0.74f, 0.88f, 1}, 0.55f);
      } else {
        draws[k].add(Mat4::trs(p, {}, {0.012f, 0.012f, 0.008f}), {1, 1, 1}, 0.9f);
      }
    }
  }
  for (auto& d : draws) {
    if (d.transforms.empty()) { if (d.id) world.r_.set_visible(d.id, false); continue; }
    const Span<const f32> transforms(d.transforms.data(), d.transforms.size()), tints(d.tints.data(), d.tints.size());
    if (d.id) {
      world.r_.set_visible(d.id, true);
      world.r_.update_instances(d.id, transforms, tints);
    } else {
      MeshInput in = d.mesh.as_input(kMaxExtensionAttributes);
      in.layers = world.layers_;
      in.material = d.material;
      in.transforms = transforms;
      in.tints = tints;
      in.pick_bvh = false;
      d.id = world.r_.allocate_id();
      if (!world.r_.upsert(d.id, in)) { world.r_.release_id(d.id); d.id = 0; }
    }
  }
}
}  // namespace kern::game
