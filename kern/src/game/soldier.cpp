// The soldier: a first-person shooter player on Box3D's character mover.
//
// Movement, look, weapon and health follow the on-foot controller of
// SpawnCity (walk 5.5 m/s, sprint 8.1 m/s, 3.6 m/s jump with a 140 ms jump
// buffer, head bob and shot camera impulses, gamepad response curves, touch
// look) and add what a complete shooter needs: crouch with headroom checks,
// coyote time, magazines and reloads, spread that blooms with movement and
// firing, aiming down sights, headshots, fall damage, regeneration, respawns
// with spawn protection and server-side lag compensation.
//
// Everything that decides the game (movement, hits, damage) runs in fixed
// steps on the authority (the standalone game or the network server); the
// camera feel (bob, recoil kick, shake, field of view) is local presentation.
#include <algorithm>
#include "kern/core/dmath.h"
#include <cmath>

#include "kern/game/geometry.h"
#include "kern/game/runtime.h"
#include "runtime_internal.h"

namespace kern::game {

using rt::kDegree;

namespace {

constexpr f32 kCoyote = 0.12f;       // s a jump still works after walking off a ledge
constexpr f32 kJumpBuffer = 0.14f;   // s a jump press waits for the ground
constexpr f32 kFallSafe = 7.7f;      // m/s landing speed without damage
constexpr f32 kFallLethal = 15.0f;   // m/s landing speed that kills
constexpr f32 kSpawnProtection = 2.5f;

Vec3 aim_direction(f32 yaw_deg, f32 pitch_deg) {
  const f32 y = yaw_deg * kDegree, p = pitch_deg * kDegree;
  return {kern::dm::cos(p) * kern::dm::cos(y), kern::dm::cos(p) * kern::dm::sin(y), -kern::dm::sin(p)};
}

/// Ray against a vertical capsule (feet, height, radius): distance along the unit ray or -1.
f32 ray_capsule(Vec3 o, Vec3 d, Vec3 feet, f32 height, f32 radius) {
  const Vec3 a = feet + Vec3{0, 0, radius}, b = feet + Vec3{0, 0, max_of(radius, height - radius)};
  f32 best = -1;
  // Cylinder part (infinite, then clipped to the segment).
  const Vec3 ao = o - a;
  const f32 dx = d.x, dy = d.y, ox = ao.x, oy = ao.y;
  const f32 qa = dx * dx + dy * dy, qb = 2 * (dx * ox + dy * oy), qc = ox * ox + oy * oy - radius * radius;
  if (qa > 1e-9f) {
    const f32 disc = qb * qb - 4 * qa * qc;
    if (disc >= 0) {
      const f32 t = (-qb - std::sqrt(disc)) / (2 * qa);
      const f32 z = o.z + d.z * t;
      if (t >= 0 && z >= a.z && z <= b.z) best = t;
    }
  }
  for (const Vec3& c : {a, b}) {
    const Vec3 oc = o - c;
    const f32 bb = dot(oc, d), cc = dot(oc, oc) - radius * radius;
    const f32 disc = bb * bb - cc;
    if (disc < 0) continue;
    const f32 t = -bb - std::sqrt(disc);
    if (t >= 0 && (best < 0 || t < best)) best = t;
  }
  return best;
}

/// Rotation of `v` about the unit `axis` by `radians`.
Vec3 rotate_about(Vec3 v, Vec3 axis, f32 radians) {
  const f32 c = kern::dm::cos(radians), s = kern::dm::sin(radians);
  return v * c + cross(axis, v) * s + axis * (dot(axis, v) * (1 - c));
}

}  // namespace

// ---------------------------------------------------------------------------
// health

f32 GameWorld::health_of(ActorId id) const {
  const auto it = health_.find(id);
  return it == health_.end() ? -1.0f : (it->second.dead ? 0.0f : it->second.hp);
}

void GameWorld::set_health(ActorId id, f32 health, f32 armor, bool dead) {
  HealthState& h = health_[id];
  h.hp = health;
  h.armor = armor;
  h.dead = dead;
}

bool GameWorld::respawn_now(ActorId pawn) {
  for (auto& q : pawns_)
    if (q->actor == pawn && q->respawn_at >= 0) { q->respawn_at = sim_time_; return true; }
  return false;
}

bool GameWorld::soldier_state(ActorId pawn, SoldierState& out) const {
  const Pawn* p = nullptr;
  for (const auto& q : pawns_) if (q->actor == pawn) p = q.get();
  const Actor* a = level_.find(pawn);
  if (!p || !a || !a->controller || a->controller->mode != ControlMode::soldier) return false;
  out = SoldierState{};
  if (const auto h = health_.find(pawn); h != health_.end()) {
    out.health = h->second.dead ? 0 : h->second.hp;
    out.armor = h->second.armor;
    out.dead = h->second.dead;
  }
  out.max_health = a->health ? a->health->max_health : 100;
  if (a->weapon) {
    out.ammo = p->mag;
    out.magazine = a->weapon->magazine;
    out.reserve = p->reserve;
    out.reload = p->reload_until >= 0 ? clamp(1 - (p->reload_until - sim_time_) / max_of(0.01f, a->weapon->reload_time), 0.0f, 1.0f) : -1;
  } else {
    out.ammo = -1;
  }
  out.spread = p->spread;
  out.respawn_in = p->respawn_at >= 0 ? max_of(0.0f, p->respawn_at - sim_time_) : -1;
  out.hits = p->hit_count;
  out.damages = p->damage_count;
  out.hit_head = p->hit_head;
  out.hit_kill = p->hit_kill;
  out.damage_yaw = p->damage_from_yaw;
  return true;
}

void GameWorld::apply_soldier_state(const SoldierState& s) {
  Pawn* p = local_;
  if (!p) return;
  hud_.soldier = true;
  hud_.health = s.health;
  hud_.max_health = s.max_health;
  hud_.armor = s.armor;
  hud_.ammo = s.ammo;
  hud_.magazine = s.magazine;
  hud_.reserve = s.reserve;
  hud_.reload = s.reload;
  hud_.spread = s.spread;
  hud_.respawn_in = s.dead ? s.respawn_in : -1;
  if (s.hits != p->hit_count) { hud_.hit_age = 0; p->hit_count = s.hits; }
  hud_.hit_head = s.hit_head;
  hud_.hit_kill = s.hit_kill;
  if (s.damages != p->damage_count) { hud_.damage_age = 0; p->damage_count = s.damages; }
  hud_.damage_yaw = rt::wrap180(s.damage_yaw - camera_yaw_);
  HealthState& h = health_[p->actor];
  h.hp = s.health;
  h.armor = s.armor;
  h.dead = s.dead;
  p->mag = s.ammo;
  p->reserve = s.reserve;
}

void GameWorld::replica_soldier(const PlayInput& in, f32 dt) {
  // Network client: the server simulates; this machine predicts what only it sees - aiming and the
  // camera kick of its own shots, and (predict_local) its own movement; without that, the crouch.
  Pawn* p = local_;
  const Actor* a = p ? level_.find(p->actor) : nullptr;
  if (!a || !a->controller || a->controller->mode != ControlMode::soldier) return;
  const bool dead = hud_.respawn_in >= 0 || (health_.count(p->actor) && health_[p->actor].dead);
  if (!p->use_mover) p->crouch = in.crouch && !dead ? min_of(1.0f, p->crouch + dt * 8) : max_of(0.0f, p->crouch - dt * 8);
  const bool sprint = in.boost && in.move_y > 0.3f && !in.aim && p->crouch < 0.5f;
  hud_.soldier = true;
  hud_.aiming = in.aim && !sprint && !dead;
  const Vec3 v = p->use_mover ? p->mover.velocity() : p->seen_vel;
  hud_.speed = length(Vec3{v.x, v.y, 0});
  if (a->weapon && in.fire && !dead && !sprint && hud_.ammo > 0 && hud_.reload < 0 && sim_time_ >= p->client_next_fire) {
    const WeaponComponent& w = *a->weapon;
    if (w.automatic || !p->fire_latch) {
      p->client_next_fire = sim_time_ + 60.0f / max_of(1.0f, w.fire_rate);
      ++p->shots;
      recoil_pitch_ = min_of(0.05f + w.recoil * kDegree, recoil_pitch_ + 0.016f + w.recoil * kDegree * 0.5f);
      recoil_yaw_ = clamp(recoil_yaw_ + 0.0042f * rt::noise(p->shots * 13u), -0.012f, 0.012f);
      recoil_roll_ = clamp(recoil_roll_ - 0.006f * rt::noise(p->shots * 17u + 3), -0.018f, 0.018f);
      shake_energy_ = min_of(1.35f, shake_energy_ + 0.78f);
      flash_until_ = now_ms_ + 45;
    }
  }
  p->fire_latch = in.fire;
}

// ---------------------------------------------------------------------------
// network play: client-side prediction of this machine's soldier (net_game.cpp drives it)

void GameWorld::control_to_motion(const Pawn& p, PawnMotion& m) {
  m.crouch = p.crouch, m.coyote = p.coyote, m.jump_buffer = p.jump_buffer, m.clock = p.clock, m.facing = p.facing;
  m.boost = p.boost, m.boost_hold = p.boost_hold, m.lift_hold = p.lift_hold, m.boost_pulse = p.boost_pulse, m.fall_speed = p.fall_speed;
  m.flip = p.flip, m.flip_dir = p.flip_dir, m.tap_time = p.tap_time, m.tap_dir = p.tap_dir, m.grip = p.grip;
  m.steer_vis = p.steer_vis, m.pitch_vis = p.pitch_vis, m.last_forward = p.last_forward;
  m.jump_latch = p.jump_latch, m.boost_latch = p.boost_latch, m.lifting = p.lifting, m.steer_released = p.steer_released;
  m.airborne = p.airborne, m.was_boosting = p.was_boosting, m.faces = p.faces;
}

void GameWorld::motion_to_control(const PawnMotion& m, Pawn& p) {
  p.crouch = m.crouch, p.coyote = m.coyote, p.jump_buffer = m.jump_buffer, p.clock = m.clock, p.facing = m.facing;
  p.boost = m.boost, p.boost_hold = m.boost_hold, p.lift_hold = m.lift_hold, p.boost_pulse = m.boost_pulse, p.fall_speed = m.fall_speed;
  p.flip = m.flip, p.flip_dir = m.flip_dir, p.tap_time = m.tap_time, p.tap_dir = m.tap_dir, p.grip = m.grip;
  p.steer_vis = m.steer_vis, p.pitch_vis = m.pitch_vis, p.last_forward = m.last_forward;
  p.jump_latch = m.jump_latch, p.boost_latch = m.boost_latch, p.lifting = m.lifting, p.steer_released = m.steer_released;
  p.airborne = m.airborne, p.was_boosting = m.was_boosting, p.faces = m.faces;
}

bool GameWorld::predicts_local() const {
  if (mode_ != SimMode::replica || !local_) return false;
  const Actor* a = level_.find(local_->actor);
  auto it = body_of_actor_.find(local_->actor);
  return a && a->controller && a->controller->mode != ControlMode::walker && it != body_of_actor_.end() && it->second->body.valid();
}

bool GameWorld::predict_local(const PlayInput& command, f32 dt, bool effects) {
  if (!predicts_local()) return false;
  Pawn& p = *local_;
  const Actor* a = level_.find(p.actor);
  const ControllerComponent& c = *a->controller;
  const physics::Body body = body_of_actor_.find(p.actor)->second->body;
  Pawn* keep = pw_;
  pw_ = &p;
  if (!driven_mode(c.mode) && !p.use_mover) possess_character(true);  // (the replica's body stays kinematic: present_local places it)
  if (driven_mode(c.mode) && physics_.body_type(body) != physics::BodyType::dynamic) physics_.set_body_type(body, physics::BodyType::dynamic);
  if (command.has_view_yaw) p.yaw = command.view_yaw;
  p.pitch = command.view_pitch;
  muted_ = !effects;
  predicting_ = true;
  if (c.mode == ControlMode::soldier) {
    const bool dead = hud_.respawn_in >= 0 || (health_.count(p.actor) && health_[p.actor].dead);
    const SoldierStep step = soldier_move(p, c, command, dt, dead, body);
    // What this machine hears and feels of its own steps at once (the server's cues of them stay away:
    // predicted_cue).
    if (step.jumped) cue(c.jump_sound, step.jumped_at, 0.5f, 1, true, audio::Bus::sfx, p.actor);
    if (step.landed) {
      if (step.fall > 3.5f) cue("builtin:land", p.mover.position(), clamp(step.fall / 14.0f, 0.25f, 1.0f), 1, true, audio::Bus::sfx, p.actor);
      if (effects) land_dip_ = min_of(0.12f, 0.02f + step.fall * 0.008f), shake_energy_ = min_of(1.35f, shake_energy_ + 0.12f + 0.05f * step.fall);
    }
    if (effects) soldier_footsteps(p, dt);
  } else {
    // The server's own step: the controller's forces (a driven player) or its mover (a character) ...
    drive_player(command, dt);
    if (driven_mode(c.mode)) {
      // ... and a physics step for a driven one.
      predict_physics_step(dt, effects);
    }
  }
  muted_ = predicting_ = false;
  pw_ = keep;
  return true;
}

bool GameWorld::local_motion(PawnMotion& out) const {
  if (!predicts_local()) return false;
  const Pawn& p = *local_;
  const Actor* a = level_.find(p.actor);
  out.walks = !driven_mode(a->controller->mode);
  if (out.walks && !p.use_mover) return false;
  if (out.walks) {
    out.mover = p.mover.state();
    out.height = p.mover.settings.height;
  } else {
    const physics::Body body = body_of_actor_.find(p.actor)->second->body;
    out.pose = physics_.pose(body);
    out.linear = physics_.linear_velocity(body);
    out.angular = physics_.angular_velocity(body);
  }
  control_to_motion(p, out);
  return true;
}

bool GameWorld::set_local_motion(const PawnMotion& m) {
  if (!predicts_local()) return false;
  Pawn& p = *local_;
  const Actor* a = level_.find(p.actor);
  const physics::Body body = body_of_actor_.find(p.actor)->second->body;
  if (m.walks != !driven_mode(a->controller->mode)) return false;
  if (m.walks) {
    if (!p.use_mover) {
      Pawn* keep = pw_;
      pw_ = &p;
      possess_character(true);
      pw_ = keep;
      if (!p.use_mover) return false;
    }
    p.mover.set_state(m.mover);
    p.mover.settings.height = m.height;  // (and the step height, as soldier_move sets it)
    p.mover.settings.step_height = clamp(m.height * 0.22f, 0.05f, max_of(0.05f, m.height - 2 * p.mover.settings.radius - 0.02f));
  } else {
    if (physics_.body_type(body) != physics::BodyType::dynamic) physics_.set_body_type(body, physics::BodyType::dynamic);
    physics_.set_pose(body, m.pose);
    physics_.set_linear_velocity(body, m.linear);
    physics_.set_angular_velocity(body, m.angular);
    physics_.set_awake(body, true);
  }
  motion_to_control(m, p);
  return true;
}

bool GameWorld::local_pose(physics::Pose& out) const {
  PawnMotion m;
  if (!local_motion(m)) return false;
  if (!m.walks) { out = m.pose; return true; }
  const Actor* a = level_.find(local_->actor);
  const f32 yaw = a->controller->mode == ControlMode::soldier ? local_->yaw * kDegree
                  : local_->faces                             ? local_->facing
                                                              : [](Quat q) { const Vec3 f = q.rotate({1, 0, 0}); return kern::dm::atan2(f.y, f.x); }(physics_.pose(body_of_actor_.find(local_->actor)->second->body).rotation);
  out = physics::Pose{m.mover.position + Vec3{0, 0, local_->mover_lift}, Quat::axis_angle({0, 0, 1}, yaw)};
  return true;
}

void GameWorld::present_local(const physics::Pose& pose) {
  if (mode_ != SimMode::replica || !local_ || !level_.find(local_->actor)) return;
  // Shown here; a walking player's (kinematic) body goes there too, a driven one's body is its own.
  replica_poses_[local_->actor] = {pose.position, pose.rotation};
  const Actor* a = level_.find(local_->actor);
  auto b = body_of_actor_.find(local_->actor);
  if (a->controller && !driven_mode(a->controller->mode) && b != body_of_actor_.end() && b->second->body.valid()) physics_.set_pose(b->second->body, pose);
}

bool GameWorld::predicted_cue(const SoundCue& cue) const {
  if (!local_ || cue.actor != local_->actor) return false;
  const Actor* a = level_.find(local_->actor);
  if (!a || !a->controller) return false;
  const ControllerComponent& c = *a->controller;
  return cue.sound == "builtin:step" || cue.sound == "builtin:land" || (!c.jump_sound.empty() && cue.sound == c.jump_sound) ||
         (!c.boost_sound.empty() && cue.sound == c.boost_sound);
}

bool GameWorld::pawn_motion(ActorId pawn, PawnMotion& out) {
  Pawn* p = pawn_of(pawn);
  const Actor* a = p ? level_.find(p->actor) : nullptr;
  if (!p || !p->commanded || !a || !a->controller || a->controller->mode == ControlMode::walker) return false;
  auto it = body_of_actor_.find(p->actor);
  if (it == body_of_actor_.end() || !it->second->body.valid()) return false;
  out.walks = !driven_mode(a->controller->mode);
  if (out.walks && !p->use_mover) return false;
  out.sequence = p->command_last;
  out.queued = static_cast<u32>(p->commands.size());
  out.starved = p->starved;
  p->starved = 0;
  if (out.walks) {
    out.mover = p->mover.state();
    out.height = p->mover.settings.height;
  } else {
    const physics::Body body = it->second->body;
    out.pose = physics_.pose(body);
    out.linear = physics_.linear_velocity(body);
    out.angular = physics_.angular_velocity(body);
  }
  control_to_motion(*p, out);
  return true;
}

void GameWorld::damage(ActorId target, f32 amount, ActorId attacker, bool head, Vec3 from) {
  auto it = health_.find(target);
  if (it == health_.end() || it->second.dead || !(amount > 0)) return;
  HealthState& h = it->second;
  Pawn* victim = pawn_of(target);
  if (victim && sim_time_ < victim->protected_until) return;
  const Actor* a = level_.find(target);
  const HealthComponent hc = a && a->health ? *a->health : HealthComponent{};
  const f32 absorbed = min_of(h.armor, amount * 0.66f);
  h.armor -= absorbed;
  h.hp -= amount - absorbed;
  h.last_damage = sim_time_;
  const Vec3 at = world_.count(target) ? world_[target].translation() : from;
  cue(hc.hit_sound, at + Vec3{0, 0, 1}, head ? 1.0f : 0.7f, head ? 1.35f : 1.0f, true, audio::Bus::sfx, target);
  Pawn* shooter = attacker ? pawn_of(attacker) : nullptr;
  if (shooter) {
    ++shooter->hit_count;
    shooter->hit_head = head;
    shooter->hit_kill = false;
  }
  if (shooter && shooter == local_) {
    hud_.hit_age = 0;
    hud_.hit_head = head;
    hud_.hit_kill = false;
  }
  const Vec3 dd = from - at;
  const f32 from_yaw = kern::dm::atan2(dd.y, dd.x) / kDegree;
  if (victim) {
    ++victim->damage_count;
    victim->damage_from_yaw = from_yaw;
  }
  if (victim && victim == local_) {
    hud_.damage_age = 0;
    hud_.damage_yaw = rt::wrap180(from_yaw - victim->yaw);
  }
  logic_fire("game.damaged", target, attacker, {{"amount", logic::Value::number(amount)}, {"head", logic::Value::boolean(head)}});
  if (h.hp > 0) return;
  // Down.
  h.hp = 0;
  h.dead = true;
  cue(hc.death_sound, at + Vec3{0, 0, 1}, 1, 1, true, audio::Bus::sfx, target);
  if (shooter) shooter->hit_kill = true;
  if (shooter && shooter == local_) hud_.hit_kill = true;
  if (shooter && hud_.status == GameStatus::playing) hud_.score += hc.points;
  const std::string who = a ? a->name : std::string("target");
  if (shooter) say(who + (head ? " down - headshot!" : " down"));
  logic_fire("game.death", target, attacker, {{"head", logic::Value::boolean(head)}});
  if (victim) {
    victim->respawn_at = sim_time_ + max_of(0.5f, hc.respawn_delay);
    if (victim == local_) hud_.respawn_in = hc.respawn_delay;
  } else {
    burst(at + Vec3{0, 0, 0.8f}, Vec3{1.6f, 0.5f, 0.2f});
    set_actor_alive(target, false);
    h.respawn_at = hc.respawn ? sim_time_ + max_of(0.1f, hc.respawn_delay) : -1;
  }
  if (hc.explode_radius > 0) {
    // Explosive: Box3D radial impulse, damage falling off with distance, flash, sound, shake.
    const f32 r = hc.explode_radius;
    const Vec3 c = at + Vec3{0, 0, 0.4f};
    physics_.explode(c, r, r * 0.5f, 6.0f);
    burst(c, {3.0f, 1.2f, 0.3f});
    burst(c + Vec3{0, 0, 0.6f}, {1.2f, 1.2f, 1.2f});
    cue("builtin:explosion", c, 1, 1, true, audio::Bus::sfx, target);
    flash_until_ = now_ms_ + 120;
    flash_at_ = c;
    if (local_) {
      Mat4 m;
      if (actor_matrix(local_->actor, m)) shake_energy_ = min_of(1.35f, shake_energy_ + clamp(1.4f - distance(m.translation(), c) / (r * 3), 0.0f, 1.2f));
    }
    std::vector<std::pair<ActorId, f32>> hurt;
    for (const auto& [other, oh] : health_) {
      if (other == target || oh.dead) continue;
      Mat4 m;
      if (!actor_matrix(other, m)) continue;
      const f32 d = distance(m.translation(), c);
      if (d < r) hurt.push_back({other, hc.explode_damage * (1 - d / r)});
    }
    for (const auto& [other, amount] : hurt) damage(other, amount, attacker, false, c);
  }
}

void GameWorld::update_health(f32 dt) {
  for (auto& [id, h] : health_) {
    const Actor* a = level_.find(id);
    const HealthComponent hc = a && a->health ? *a->health : HealthComponent{};
    if (h.dead) {
      if (pawn_of(id)) continue;  // pawns respawn below
      if (h.respawn_at >= 0 && sim_time_ >= h.respawn_at) {
        h = HealthState{hc.max_health, hc.armor};
        set_actor_alive(id, true);
        logic_fire("game.respawn", id, 0);
      }
      continue;
    }
    if (hc.regen_delay > 0 && hc.regen_rate > 0 && sim_time_ - h.last_damage > hc.regen_delay)
      h.hp = min_of(hc.max_health, h.hp + hc.regen_rate * dt);
  }
  for (auto& pawn : pawns_) {
    if (pawn->respawn_at < 0 || sim_time_ < pawn->respawn_at) continue;
    pawn->respawn_at = -1;
    const Actor* a = level_.find(pawn->actor);
    const HealthComponent hc = a && a->health ? *a->health : HealthComponent{};
    health_[pawn->actor] = HealthState{hc.max_health, hc.armor};
    pawn->protected_until = sim_time_ + kSpawnProtection;
    if (a && a->weapon) { pawn->mag = a->weapon->magazine; pawn->reserve = a->weapon->reserve; }
    pawn->reload_until = -1;
    Pawn* keep = pw_;
    pw_ = pawn.get();
    respawn_player();
    pw_ = keep;
    if (pawn.get() == local_) hud_.respawn_in = -1;
    logic_fire("game.respawn", pawn->actor, 0);
  }
}

// ---------------------------------------------------------------------------
// movement and weapon (fixed steps on the authority)

GameWorld::SoldierStep GameWorld::soldier_move(Pawn& p, const ControllerComponent& c, const PlayInput& in, f32 dt, bool dead, physics::Body body) {
  physics::CharacterMover& mover = p.mover;
  SoldierStep r;
  // Camera-relative wish direction.
  const f32 yaw = p.yaw * kDegree;
  const Vec3 forward{kern::dm::cos(yaw), kern::dm::sin(yaw), 0}, right{kern::dm::sin(yaw), -kern::dm::cos(yaw), 0};
  Vec3 wish = right * clamp(in.move_x, -1.0f, 1.0f) + forward * clamp(in.move_y, -1.0f, 1.0f);
  if (length(wish) > 1) wish = normalize(wish);
  if (dead) wish = {};

  // Crouch (hold), standing up only with headroom.
  const f32 stand = max_of(0.6f, mover.settings.height / max_of(0.4f, 1 - 0.4f * p.crouch));
  const bool want_crouch = in.crouch && !dead;
  if (want_crouch) p.crouch = min_of(1.0f, p.crouch + dt * 8);
  else if (p.crouch > 0) {
    const physics::Capsule cap = mover.capsule();
    const f32 rise = stand - mover.settings.height;
    const f32 free = rise > 0.001f ? physics_.cast_mover(mover.position(), cap, Vec3{0, 0, rise}, mover.settings.mask_bits, body) : 1.0f;
    if (free > 0.99f) p.crouch = max_of(0.0f, p.crouch - dt * 8);
  }
  mover.settings.height = stand * (1 - 0.4f * p.crouch);
  mover.settings.step_height = clamp(mover.settings.height * 0.22f, 0.05f, max_of(0.05f, mover.settings.height - 2 * mover.settings.radius - 0.02f));

  // Speeds: walk, sprint (forward only, not while aiming or crouched), crouch, aim.
  r.sprint = in.boost && c.boost && in.move_y > 0.3f && !in.aim && p.crouch < 0.5f && !dead;
  const f32 walk = max_of(0.1f, c.max_speed);
  mover.settings.max_speed = (p.crouch > 0.5f ? min_of(walk, c.crouch_speed) : in.aim ? walk * 0.6f : walk) * clamp(in.speed_scale, 0.1f, 2.5f);
  mover.settings.sprint = r.sprint ? max_of(1.0f, c.boost_speed / mover.settings.max_speed) : 1.0f;

  // Jump: buffered presses and coyote time.
  const bool jump_pressed = in.jump && !p.jump_latch && !dead;
  p.jump_latch = in.jump;
  if (jump_pressed) p.jump_buffer = kJumpBuffer;
  else p.jump_buffer = max_of(0.0f, p.jump_buffer - dt);
  p.coyote = mover.on_ground() ? kCoyote : max_of(0.0f, p.coyote - dt);
  if (p.jump_buffer > 0 && p.coyote > 0 && c.jump_speed > 0 && p.crouch < 0.5f) {
    mover.jump(c.jump_speed);
    p.jump_buffer = 0;
    p.coyote = 0;
    r.jumped = true;
    r.jumped_at = mover.position();
  }
  const bool was_ground = mover.on_ground();
  r.fall = -mover.velocity().z;
  mover.step(physics_, dt, wish, false, r.sprint, body);
  r.landed = mover.on_ground() && !was_ground;
  return r;
}

void GameWorld::soldier_footsteps(Pawn& p, f32 dt) {
  // Footsteps on an interval that shortens with speed.
  const Vec3 hv{p.mover.velocity().x, p.mover.velocity().y, 0};
  const f32 speed = length(hv);
  if (p.mover.on_ground() && speed > 0.55f) {
    p.stride += dt;
    const f32 interval = clamp(0.50f - 0.025f * speed, 0.27f, 0.48f) * (p.crouch > 0.5f ? 1.4f : 1.0f);
    if (p.stride >= interval) {
      p.stride = 0;
      ++p.steps;
      const f32 vary = 0.9f + 0.2f * static_cast<f32>((p.steps * 2654435761u >> 16) % 1000) / 1000.0f;
      cue("builtin:step", p.mover.position(), clamp(0.2f + speed * 0.05f, 0.2f, 0.6f) * (p.crouch > 0.5f ? 0.5f : 1.0f), vary, true, audio::Bus::sfx, p.actor);
    }
  } else {
    p.stride = 0.2f;
  }
}

void GameWorld::drive_soldier(const PlayInput& in, f32 dt) {
  const Actor* a = level_.find(pw_->actor);
  auto it = body_of_actor_.find(pw_->actor);
  if (!a || !a->controller || it == body_of_actor_.end() || !it->second->body.valid()) return;
  const ControllerComponent& c = *a->controller;
  const physics::Body body = it->second->body;
  if (!pw_->use_mover) possess_character(true);
  if (!pw_->use_mover) return;
  physics::CharacterMover& mover = pw_->mover;
  const auto hs = health_.find(pw_->actor);
  const bool dead = hs != health_.end() && hs->second.dead;
  const bool local = pw_ == local_;
  // History for lag compensation (feet over the last second).
  pw_->history.push_back({sim_time_, mover.position()});
  if (pw_->history.size() > 128) pw_->history.erase(pw_->history.begin(), pw_->history.begin() + 32);

  const SoldierStep step = soldier_move(*pw_, c, in, dt, dead, body);
  const bool sprint = step.sprint;
  const f32 walk = max_of(0.1f, c.max_speed);
  if (step.jumped) cue(c.jump_sound, step.jumped_at, 0.5f, 1, true, audio::Bus::sfx, pw_->actor);
  if (step.landed) {
    const f32 fall = step.fall;
    if (fall > 3.5f) cue("builtin:land", mover.position(), clamp(fall / 14.0f, 0.25f, 1.0f), 1, true, audio::Bus::sfx, pw_->actor);
    if (local) land_dip_ = min_of(0.12f, 0.02f + fall * 0.008f), shake_energy_ = min_of(1.35f, shake_energy_ + 0.12f + 0.05f * fall);
    if (fall > kFallSafe && !dead) damage(pw_->actor, 100 * (fall - kFallSafe) / (kFallLethal - kFallSafe), 0, false, mover.position());
  }
  // Face the view (the body turns with the camera).
  const f32 yaw = pw_->yaw * kDegree;
  physics_.set_target_pose(body, physics::Pose{mover.position() + Vec3{0, 0, pw_->mover_lift}, Quat::axis_angle({0, 0, 1}, yaw)}, dt);
  soldier_footsteps(*pw_, dt);
  const f32 speed = length(Vec3{mover.velocity().x, mover.velocity().y, 0});
  for (const physics::MoverPlane& mp : mover.planes()) touched(mp.shape, mp.body);

  // Weapon.
  if (a->weapon && !dead) {
    const WeaponComponent& w = *a->weapon;
    if (pw_->reload_until >= 0 && sim_time_ >= pw_->reload_until) {
      const i32 take = min_of(w.magazine - pw_->mag, pw_->reserve);
      pw_->mag += take;
      pw_->reserve -= take;
      pw_->reload_until = -1;
    }
    const bool reloading = pw_->reload_until >= 0;
    const bool want_reload = (in.reload || (in.fire && pw_->mag == 0)) && !reloading && pw_->mag < w.magazine && pw_->reserve > 0;
    if (want_reload) {
      pw_->reload_until = sim_time_ + w.reload_time;
      cue(w.reload_sound, mover.position() + Vec3{0, 0, 1.2f}, 0.8f, 1, true, audio::Bus::sfx, pw_->actor);
    }
    const bool trigger = w.automatic ? in.fire : (in.fire && !pw_->fire_latch);
    if (in.fire && !pw_->fire_latch && pw_->mag == 0 && pw_->reserve == 0) cue("builtin:click", mover.position() + Vec3{0, 0, 1.2f}, 0.6f, 1, true, audio::Bus::sfx, pw_->actor);
    pw_->fire_latch = in.fire;
    if (trigger && !sprint && pw_->reload_until < 0 && pw_->mag > 0 && sim_time_ >= pw_->next_fire) fire_weapon(in, w);
    // Spread: base by stance, bloom from movement, air and shots (decays).
    f32 base = in.aim ? w.aim_spread : w.spread;
    base *= 1 + clamp(speed / max_of(1.0f, walk), 0.0f, 1.6f) * (in.aim ? 0.5f : 1.0f);
    if (!mover.on_ground()) base *= 2.5f;
    if (pw_->crouch > 0.5f) base *= 0.7f;
    pw_->spread = rt::damp(pw_->spread, base, 10, dt);
  }
  if (local) {
    hud_.soldier = true;
    hud_.speed = speed;
    hud_.aiming = in.aim && !sprint && !dead;
    if (a->weapon) {
      hud_.ammo = pw_->mag;
      hud_.magazine = a->weapon->magazine;
      hud_.reserve = pw_->reserve;
      hud_.reload = pw_->reload_until >= 0 ? clamp(1 - (pw_->reload_until - sim_time_) / max_of(0.01f, a->weapon->reload_time), 0.0f, 1.0f) : -1;
      hud_.spread = pw_->spread;
    }
    if (hs != health_.end()) {
      hud_.health = hs->second.dead ? 0 : hs->second.hp;
      hud_.max_health = a->health ? a->health->max_health : 100;
      hud_.armor = hs->second.armor;
    }
    if (pw_->respawn_at >= 0) hud_.respawn_in = max_of(0.0f, pw_->respawn_at - sim_time_);
  }
}

void GameWorld::fire_weapon(const PlayInput& in, const WeaponComponent& w) {
  physics::CharacterMover& mover = pw_->mover;
  const physics::Body self = body_of_actor_[pw_->actor]->body;
  pw_->next_fire = sim_time_ + 60.0f / max_of(1.0f, w.fire_rate);
  --pw_->mag;
  ++pw_->shots;
  const f32 eye_h = (a_eye_height(pw_->actor)) * (1 - 0.4f * pw_->crouch);
  const Vec3 eye = mover.position() + Vec3{0, 0, eye_h};
  const Vec3 aim = aim_direction(pw_->yaw, pw_->pitch);
  const Vec3 side = normalize(cross(aim, {0, 0, 1}), {0, 1, 0});
  const Vec3 up = cross(side, aim);
  const Vec3 muzzle = eye + aim * 0.6f + side * 0.12f - up * 0.12f;
  cue(w.fire_sound, muzzle, 1, 0.98f + 0.04f * (rt::noise(pw_->shots * 7 + static_cast<u32>(pw_->actor)) * 0.5f + 0.5f), true, audio::Bus::sfx, pw_->actor);
  const f32 rewind = clamp(in.rewind, 0.0f, 0.5f);
  for (i32 pellet = 0; pellet < max_of(1, w.pellets); ++pellet) {
    // Deterministic cone: uniform over the disc of the spread angle.
    const u32 seed = static_cast<u32>(pw_->actor) * 7919u + pw_->shots * 104729u + static_cast<u32>(pellet) * 31u;
    const f32 r = std::sqrt(rt::noise(seed) * 0.5f + 0.5f) * pw_->spread * kDegree;
    const f32 t = (rt::noise(seed + 1) * 0.5f + 0.5f) * 6.2831853f;
    const Vec3 dir = normalize(rotate_about(rotate_about(aim, up, r * kern::dm::cos(t)), side, r * kern::dm::sin(t)));
    // World hit (Box3D ray from the eye; the shooter's own body is skipped).
    physics::RayHit hit = physics_.cast_ray(eye, dir * w.range, ~0ull, self);
    f32 best = hit.hit ? hit.fraction * w.range : w.range;
    ActorId target = 0;
    bool head = false;
    Vec3 point = eye + dir * best;
    Vec3 normal = hit.hit ? hit.normal : Vec3{0, 0, 1};
    u8 surface = hit.hit ? 1 : 0;
    // Other pawns where the shooter saw them (lag compensation), as capsules.
    for (auto& other : pawns_) {
      if (other.get() == pw_ || other->history.empty()) continue;
      const auto oh = health_.find(other->actor);
      if (oh != health_.end() && oh->second.dead) continue;
      Vec3 feet = other->mover.position();
      if (rewind > 0) {
        const f32 when = sim_time_ - rewind;
        for (std::size_t k = other->history.size(); k-- > 0;)
          if (other->history[k].first <= when) { feet = other->history[k].second; break; }
      }
      if (!other->use_mover) {
        Mat4 m;
        if (actor_matrix(other->actor, m)) feet = m.translation() - Vec3{0, 0, other->mover_lift};
      }
      const f32 height = other->mover.settings.height;
      const f32 d = ray_capsule(eye, dir, feet, height, other->mover.settings.radius + 0.05f);
      if (d >= 0 && d < best) {
        best = d;
        target = other->actor;
        point = eye + dir * d;
        head = point.z > feet.z + height - 0.32f;
        hit.hit = false;  // the pawn is in front of whatever the ray hit
        surface = 3;
        normal = dir * -1.0f;
      }
    }
    if (hit.hit) {
      // Actor of the hit shape (a welded child like a head) and the nearest actor with health.
      ActorId hit_actor = static_cast<ActorId>(physics_.shape_user(hit.shape));
      if (!hit_actor) hit_actor = actor_for_body(hit.body);
      for (const Actor* x = level_.find(hit_actor); x; x = level_.find(x->parent)) {
        if (std::find(x->tags.begin(), x->tags.end(), "head") != x->tags.end()) head = true;
        if (health_.count(x->id)) { target = x->id; break; }
      }
      point = hit.point;
      if (target) surface = 3;
      else if (physics_.body_valid(hit.body) && physics_.body_type(hit.body) != physics::BodyType::fixed) surface = 2;
      if (physics_.body_valid(hit.body) && physics_.body_type(hit.body) == physics::BodyType::dynamic)
        physics_.apply_linear_impulse(hit.body, dir * w.impulse, hit.point);
    }
    if (target) damage(target, w.damage * (head ? w.headshot : 1.0f), pw_->actor, head, eye);
    ShotEvent s;
    s.from = muzzle;
    s.to = point;
    s.shooter = pw_->actor;
    s.hit = target;
    s.impact = best < w.range;
    s.head = head;
    s.normal = normal;
    s.surface = surface;
    if (shots_.size() < 256) shots_.push_back(s);
  }
  // Bloom and (local) camera kick.
  pw_->spread += w.recoil * 0.35f;
  if (pw_ == local_) {
    recoil_pitch_ = min_of(0.05f + w.recoil * kDegree, recoil_pitch_ + 0.016f + w.recoil * kDegree * 0.5f);
    recoil_yaw_ = clamp(recoil_yaw_ + 0.0042f * rt::noise(pw_->shots * 13u), -0.012f, 0.012f);
    recoil_roll_ = clamp(recoil_roll_ - 0.006f * rt::noise(pw_->shots * 17u + 3), -0.018f, 0.018f);
    shake_energy_ = min_of(1.35f, shake_energy_ + 0.78f);
    flash_until_ = now_ms_ + 45;
    flash_at_ = muzzle;
  }
}

f32 GameWorld::a_eye_height(ActorId actor) const {
  const Actor* a = level_.find(actor);
  return a && a->controller ? a->controller->eye_height : 1.62f;
}

// ---------------------------------------------------------------------------
// camera (local presentation)

void GameWorld::soldier_camera(Camera& cam, f32 dt, const PlayInput& in, const ControllerComponent& c) {
  Pawn* p = local_;
  if (!p) return;
  const Actor* a = level_.find(p->actor);
  const WeaponComponent* w = a && a->weapon ? &*a->weapon : nullptr;
  const bool aiming = hud_.aiming && w;
  // Aim down sights (first_person_controller_v5.mjs stepAds): the blend eases to the goal with a
  // 75 ms time constant (a scope 1.6x slower); a gun zooms with it, a scope (sniper) only shows its
  // full magnification once the eye is at the glass (blend > .85) and x 1.45 at most before that.
  // The look speed divides by the zoom of this frame (applyMouseLook adsZ).
  const bool scope = w && w->kind == WeaponKind::sniper;
  {
    const f32 goal = aiming ? 1.0f : 0.0f;
    aim_blend_ += (goal - aim_blend_) * (1 - kern::dm::exp(-dt / (scope ? 0.075f * 1.6f : 0.075f)));
    if (std::fabs(aim_blend_ - goal) < 0.002f) aim_blend_ = goal;
  }
  const f32 full_zoom = w ? max_of(1.0f, kern::dm::tan(c.camera_fov * 0.5f * kDegree) / kern::dm::tan(w->aim_fov * 0.5f * kDegree)) : 1.0f;
  const f32 zoom = scope ? (aim_blend_ > 0.85f ? full_zoom : 1 + (min_of(full_zoom, 1.45f) - 1) * aim_blend_) : 1 + (full_zoom - 1) * aim_blend_;
  const f32 sens = c.look_sensitivity / max_of(1.0f, zoom);
  // Mouse / touch deltas arrive in degrees.
  camera_yaw_ -= in.look_x * sens;
  camera_yaw_ += in.turn_deg;
  camera_pitch_ += in.look_y * sens;
  // Gamepad right stick: radial deadzone, outer saturation, a dynamic response curve and rate ramping.
  {
    f32 sx = in.look_stick_x, sy = in.look_stick_y;
    const f32 m = std::sqrt(sx * sx + sy * sy);
    f32 mag = 0;
    if (m > 0.05f) {
      const f32 n = clamp((m - 0.05f) / (0.97f - 0.05f), 0.0f, 1.0f);
      // Hermite through (0,0) (.3,.24) (.7,.5) (.9,.89) (1,1), blended with linear.
      const f32 xs[5] = {0, 0.3f, 0.7f, 0.9f, 1}, ys[5] = {0, 0.24f, 0.5f, 0.89f, 1};
      f32 curve = 1;
      for (int i = 0; i < 4; ++i)
        if (n <= xs[i + 1]) { const f32 t = (n - xs[i]) / (xs[i + 1] - xs[i]); const f32 s = t * t * (3 - 2 * t); curve = ys[i] + (ys[i + 1] - ys[i]) * s; break; }
      mag = clamp(0.045f + (1 - 0.045f) * (0.5f * curve + 0.5f * n), 0.0f, 1.0f);
      sx = sx / m * mag;
      sy = sy / m * mag;
    } else {
      sx = sy = 0;
    }
    const f32 target_x = sx * 3.75f / kDegree * sens, target_y = sy * 3.40f / kDegree * sens;
    const f32 kx = std::fabs(target_x) > std::fabs(look_rate_x_) && target_x * look_rate_x_ >= 0 ? 26.0f : 40.0f;
    const f32 ky = std::fabs(target_y) > std::fabs(look_rate_y_) && target_y * look_rate_y_ >= 0 ? 26.0f : 40.0f;
    look_rate_x_ = rt::damp(look_rate_x_, target_x, kx, dt);
    look_rate_y_ = rt::damp(look_rate_y_, target_y, ky, dt);
    camera_yaw_ -= look_rate_x_ * dt;
    camera_pitch_ += look_rate_y_ * dt;
  }
  camera_pitch_ = clamp(camera_pitch_, -89.3f, 89.3f);
  camera_yaw_ = rt::wrap180(camera_yaw_);
  // Eye: interpolated pawn position, crouch, death fall.
  Mat4 m;
  Vec3 feet = p->mover.position();
  if (actor_matrix(p->actor, m)) feet = m.translation() - Vec3{0, 0, p->mover_lift};
  const auto hs = health_.find(p->actor);
  const bool dead = (hs != health_.end() && hs->second.dead) || (mode_ == SimMode::replica && hud_.respawn_in >= 0);
  f32 eye_h = c.eye_height * (1 - 0.4f * p->crouch);
  f32 roll = 0;
  if (dead) { eye_h = 0.3f; roll = 1.2f; }
  // Velocity: the mover's on the authority, measured from the presented poses on a replica.
  if (dt > 0) {
    if (p->seen_valid) p->seen_vel = p->seen_vel + ((feet - p->seen_feet) / dt - p->seen_vel) * min_of(1.0f, dt * 12);
    p->seen_feet = feet;
    p->seen_valid = true;
  }
  const bool replica = mode_ == SimMode::replica;
  const Vec3 vel = replica ? p->seen_vel : p->mover.velocity();
  const bool grounded = replica ? std::fabs(vel.z) < 0.6f : p->mover.on_ground();
  // Head bob (weight follows speed, phase follows speed).
  const Vec3 hv{vel.x, vel.y, 0};
  const f32 speed = length(hv);
  const bool sprinting = speed > c.max_speed * 1.1f;
  const f32 bob_target = c.head_bob && grounded && speed > 0.12f ? clamp(speed / (sprinting ? 7.2f : 4.8f), 0.0f, 1.0f) : 0.0f;
  bob_weight_ = rt::damp(bob_weight_, bob_target, bob_target > bob_weight_ ? 9.0f : 13.0f, dt);
  bob_phase_ += 6.2831853f * (1.42f + 0.105f * speed) * dt;
  const f32 bs = bob_weight_ * (sprinting ? 1.2f : 1.0f) * (aiming ? 0.25f : 1.0f);
  // Shot impulse and shake decay.
  recoil_pitch_ *= kern::dm::exp(-8.5f * dt);
  recoil_yaw_ *= kern::dm::exp(-11.5f * dt);
  recoil_roll_ *= kern::dm::exp(-13.0f * dt);
  shake_energy_ *= kern::dm::exp(-15.0f * dt);
  land_dip_ *= kern::dm::exp(-9.0f * dt);
  const f32 sp = bob_phase_;
  const f32 sh = shake_energy_ * shake_energy_;
  const f32 noise_t = static_cast<f32>(now_ms_ * 0.054);
  const f32 yaw = camera_yaw_ * kDegree + kern::dm::sin(sp) * 0.0017f * bs + recoil_yaw_ + kern::dm::sin(noise_t * 1.3f) * 0.0015f * sh;
  const f32 pitch = camera_pitch_ * kDegree - kern::dm::sin(2 * sp) * 0.0031f * bs - recoil_pitch_ + kern::dm::sin(noise_t * 1.7f) * 0.0012f * sh;
  roll += kern::dm::sin(sp) * 0.0044f * bs + recoil_roll_ + kern::dm::sin(noise_t * 1.1f) * 0.0028f * sh;
  const Vec3 dir{kern::dm::cos(pitch) * kern::dm::cos(yaw), kern::dm::cos(pitch) * kern::dm::sin(yaw), -kern::dm::sin(pitch)};
  const Vec3 side = normalize(cross(dir, {0, 0, 1}), {0, 1, 0});
  Vec3 eye = feet + Vec3{0, 0, eye_h - land_dip_} + side * (kern::dm::sin(sp) * 0.014f * bs) + Vec3{0, 0, -kern::dm::cos(2 * sp) * 0.017f * bs};
  eye += side * (kern::dm::sin(noise_t) * 0.0024f * sh) + Vec3{0, 0, kern::dm::sin(noise_t * 0.9f) * 0.002f * sh};
  cam.eye = eye;
  cam.target = eye + dir * 10;
  cam.up = rotate_about(Vec3{0, 0, 1}, dir, roll);
  cam.near = 0.03f;
  cam.far = 4000;
  cam.orthographic = false;
  // Field of view: sprint widens a little (75 ms); the sights' zoom through tan (true magnification).
  const f32 fov_target = c.camera_fov + (sprinting ? 5.0f : 0.0f);
  if (fov_now_ <= 0) fov_now_ = fov_target;
  fov_now_ = rt::damp(fov_now_, fov_target, 1 / 0.075f, dt);
  const f32 fov = 2 * std::atan(kern::dm::tan(fov_now_ * 0.5f * kDegree) / max_of(1.0f, zoom));
  cam.fov = fov;
  hud_.fov = fov / kDegree;
  camera_eye_ = eye;
  hud_.hit_age += dt;
  hud_.damage_age += dt;
}

// ---------------------------------------------------------------------------
// view model, tracers, muzzle flash

void GameWorld::present_soldier(f64 now_ms) {
  // The art (rigs, view model, tracers, decals ...) is drawn by present_soldier_art; this keeps
  // the muzzle light: a point light at the muzzle for a moment after each shot.
  for (const ShotEvent& s : shots_) {
    if (s.shooter && (!local_ || s.shooter != local_->actor)) flash_until_ = max_of(flash_until_, now_ms + 30);
    flash_at_ = s.from;
  }
  shots_.clear();
}

}  // namespace kern::game
