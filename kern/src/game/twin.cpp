#include "kern/game/twin.h"

#include <cmath>

#include "kern/game/demos.h"
#include "kern/game/servo.h"
#include "kern/game/walker.h"

namespace kern::game {

namespace {

constexpr i32 kParts = 16;   // trunk, the 14 links, the beak's lower half (add_micro_duck's actors)

bool whole(f32 v) { return std::isfinite(v); }

/// A small turn as its three angles (rad) about x, y, z: for the ghost's tilt against the real trunk.
Vec3 rotation_vector(Quat q) {
  if (q.w < 0) q = {-q.x, -q.y, -q.z, -q.w};
  const f32 s = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z);
  if (s < 1e-9f) return {2 * q.x, 2 * q.y, 2 * q.z};
  const f32 angle = 2 * std::atan2(s, q.w);
  return {q.x / s * angle, q.y / s * angle, q.z / s * angle};
}

}  // namespace

Level Twin::stage(const std::string& servos, f32 robot_mass, ActorId& figure, ActorId& ghost) {
  Level l = empty_level();
  l.name = "Zwilling";
  l.world.ground = true;
  l.world.ground_friction = 1.0f;
  l.world.time_scale = kWalkerSlow;   // the real robot's pace
  l.world.player = 0;
  l.world.time_of_day = 0.42f;
  l.world.ao_radius = 0.8f;           // the duck's scale (as its example level)
  l.world.shadow_distance = 10;
  ServoProfile profile;
  const bool known = servo_profile_named(servos, profile);
  if (known && robot_mass > 0) profile.robot_mass = robot_mass;
  // The ghost: the simulated robot, everything of it touching the floor as on the real one. Told what
  // the real robot's servos are told (set_walker_targets): no network of its own runs.
  ghost = add_micro_duck(l, {0, 0, 0});
  if (Actor* a = l.find(ghost); a && a->controller) {
    a->controller->autonomous = false;
    if (known) a->controller->servos = servos;
  }
  if (known) set_micro_duck_servos(l, ghost, profile);
  for (i32 i = 0; i < kParts; ++i)
    if (Actor* a = l.find(ghost + static_cast<ActorId>(i)); a && a->mesh) a->mesh->material.opacity = 0.4f;
  // The real robot's figure: shown where the measurements have it, moved by nothing else.
  figure = add_micro_duck(l, {0, 0, 0});
  for (i32 i = 0; i < kParts; ++i) {
    Actor* a = l.find(figure + static_cast<ActorId>(i));
    if (!a) continue;
    a->joints.clear();
    a->colliders.clear();
    a->controller.reset();
    if (a->body) a->body->motion = Motion::kinematic;
  }
  if (Actor* a = l.find(figure)) a->name = "Real duck";
  if (Actor* a = l.find(ghost)) a->name = "Ghost";
  return l;
}

bool Twin::begin(GameWorld& world, ActorId figure, ActorId ghost, i32 window) {
  end();
  GameWorld::WalkerBody body;
  if (!world.walker_body(ghost, body) || !world.set_walker_figure(figure, body)) return false;
  world_ = &world;
  figure_ = figure;
  ghost_ = ghost;
  window_ = clamp(window, 1, kLongestWindow);
  // The ghost stands at home until the first tick tells it otherwise.
  f32 home[14];
  for (i32 j = 0; j < 14; ++j) home[j] = micro_duck_joint(j).home;
  world.set_walker_targets(ghost, home);
  real_ = body;
  since_ = -1;
  placed_ = false;
  support_ = -1;
  windows_ = ticks_ = lost_ = 0;
  clear();
  return true;
}

void Twin::end() {
  if (world_) world_->set_walker_targets(ghost_, nullptr);
  world_ = nullptr;
}

void Twin::clear() {
  sums_.assign(static_cast<std::size_t>(window_), std::vector<Sum>(kValues));
  reached_.assign(static_cast<std::size_t>(window_), 0);
  last_.clear();
  current_.clear();
  windows_ = 0;
}

bool Twin::tick(const TwinTick& t) {
  if (!world_) return false;
  const Quat& q = t.attitude;
  const f32 qq = q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
  bool numbers = whole(qq) && qq > 0.5f && qq < 2.0f && whole(t.gyro.x) && whole(t.gyro.y) && whole(t.gyro.z) && t.gain > 0 && t.gain <= 1;
  for (i32 j = 0; j < 14; ++j) numbers = numbers && whole(t.joint[j]) && whole(t.speed[j]) && whole(t.target[j]);
  if (!numbers) return false;
  const bool gap = ticks_ > 0 && t.tick != last_tick_ + 1;
  if (gap) ++lost_;
  last_tick_ = t.tick;
  ++ticks_;

  // ---- the real robot's body, as far as it measures it -----------------------------------------
  const f32 norm = 1 / std::sqrt(qq);
  GameWorld::WalkerBody real;
  real.rotation = Quat{q.x * norm, q.y * norm, q.z * norm, q.w * norm};
  real.spin = real.rotation.rotate(t.gyro);
  for (i32 j = 0; j < 14; ++j) {
    real.joint[j] = t.joint[j] - micro_duck_joint(j).home;
    real.joint_speed[j] = t.speed[j];
  }
  // ... and where it is: on its lowest point, and moved as the point it rested on moved under it. After
  // a lost tick it rests where it was (what it did meanwhile nobody measured).
  GameWorld::WalkerSupport low, same;
  if (!GameWorld::walker_support(real, low)) return false;
  Vec3 place = real_.position;
  if (placed_ && !gap && support_ >= 0 && GameWorld::walker_support(real, same, support_)) place = resting_ - same.at;
  place.z = -low.at.z;
  real.position = place;
  real.velocity = low.velocity * -1.0f;   // (the resting point rests: the trunk moves against it)
  support_ = low.point;
  resting_ = place + low.at;
  placed_ = true;
  real_ = real;
  world_->set_walker_figure(figure_, real);

  // ---- the ghost against it ----------------------------------------------------------------------
  GameWorld::WalkerBody ghost;
  world_->walker_body(ghost_, ghost);
  if (since_ >= 1 && !gap) {
    f32 d[kValues];
    for (i32 j = 0; j < 14; ++j) d[j] = ghost.joint[j] - real.joint[j];
    const Quat back{-real.rotation.x, -real.rotation.y, -real.rotation.z, real.rotation.w};
    const Vec3 tilt = rotation_vector(back * ghost.rotation);
    const Quat ghost_back{-ghost.rotation.x, -ghost.rotation.y, -ghost.rotation.z, ghost.rotation.w};
    const Vec3 gyro = ghost_back.rotate(ghost.spin) - t.gyro;
    const Vec3 off = ghost.position - real.position;
    d[14] = tilt.x; d[15] = tilt.y; d[16] = tilt.z;
    d[17] = gyro.x; d[18] = gyro.y; d[19] = gyro.z;
    d[20] = off.x; d[21] = off.y; d[22] = off.z;
    const std::size_t h = static_cast<std::size_t>(since_ - 1);
    for (i32 k = 0; k < kValues; ++k) {
      Sum& s = sums_[h][static_cast<std::size_t>(k)];
      s.sum += d[k];
      s.squares += static_cast<f64>(d[k]) * d[k];
      s.most = max_of(s.most, std::fabs(d[k]));
    }
    ++reached_[h];
    current_.emplace_back(d, d + kValues);
  }
  if (since_ < 0 || since_ >= window_ || gap) {
    // A window ends (or begins): the ghost into the real robot's body.
    if (since_ >= window_) {
      last_ = std::move(current_);
      ++windows_;
    }
    current_.clear();
    world_->set_walker_body(ghost_, real);
    since_ = 0;
  }
  // What the real robot's servos were told in this tick, and one control tick of the world.
  world_->set_walker_targets(ghost_, t.target, t.gain);
  i32 guard = 0;
  do { world_->step_once({}); } while (!world_->walker_tick_due(ghost_) && ++guard < 64);
  ++since_;
  return true;
}

std::vector<TwinDifference> Twin::differences() const {
  std::vector<TwinDifference> out(static_cast<std::size_t>(window_));
  for (i32 h = 0; h < window_; ++h) {
    TwinDifference& d = out[static_cast<std::size_t>(h)];
    d.ticks = h + 1;
    d.windows = reached_[static_cast<std::size_t>(h)];
    const f64 n = max_of(1, d.windows);
    auto spread = [&](i32 k) {
      const Sum& s = sums_[static_cast<std::size_t>(h)][static_cast<std::size_t>(k)];
      return TwinSpread{static_cast<f32>(s.sum / n), static_cast<f32>(std::sqrt(s.squares / n)), s.most};
    };
    for (i32 j = 0; j < 14; ++j) d.joint[j] = spread(j);
    for (i32 a = 0; a < 3; ++a) {
      d.tilt[a] = spread(14 + a);
      d.gyro[a] = spread(17 + a);
      d.place[a] = spread(20 + a);
    }
  }
  return out;
}

}  // namespace kern::game
