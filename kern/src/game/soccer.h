// Pollen Robotics' autonomous soccer (robotd/src/soccer.rs of pollen-robotics/microduck @ 600d123,
// Apache-2.0), ported line for line: the module the robot's daemon runs while robot.soccer is on.
// GameWorld drives it (walker_brain.cpp: the camera's looks, the pose, the kick); its own tests are
// ported too (kern/tests/test_main.cpp, soccer_*).
#pragma once

#include <algorithm>
#include <cmath>
#include <string>

#include "kern/core/base.h"
#include "kern/core/dmath.h"

namespace kern::game {

/// The head joints that point the camera at a point in the trunk's frame (walker.cpp).
void micro_duck_look_at(const f64 target_in_trunk[3], f64 neck, f64 out[4]);
f32 micro_duck_standing_height();

// ---- robotd/src/soccer.rs (pollen-robotics/microduck @ 600d123): autonomous soccer -----------------
//
// The module as the original has it, tick for tick: no ball known -> turn in place at search_vyaw;
// beyond approach_m -> turn to face it, then walk straight at it (align_rad with its hysteresis);
// nearer -> the foot is chosen (the side the ball is on), turn to aim that foot's line at the ball,
// then step until it sits at (kick_x_m, +-kick_y_m), in it for settle_ms (or stalled near it for
// stall_ms) -> stand still with the head neutral for ready_ms -> kick_left / kick_right; while the
// kick runs (cooldown_ms) nothing is asked and the ball is forgotten. Its [soccer] defaults
// (robotd-params SoccerParams::default, mediad's BallDetectParams: 5 looks a second while nothing
// is in sight, 15 while following). Time in real seconds.
struct Soccer {
  struct Params {  // robotd-params SoccerParams::default(), mediad's BallDetectParams (the rates)
    f64 search_hz = 5.0, track_hz = 15.0;
    bool head = true, walk = true, kick = true;
    f64 ball_radius_m = 0.035, memory_s = 3.0, close_memory_s = 10.0, max_range_m = 3.0, floor_offset_m = 0.0;
    f64 search_vyaw = 0.5, approach_m = 0.45, align_rad = 0.25;
    f64 kick_x_m = 0.15, kick_y_m = 0.05, tol_x_m = 0.04, tol_y_m = 0.025;
    f64 settle_s = 0.3, stall_s = 1.5, ready_s = 0.6, cooldown_s = 2.5;
    f64 k_x = 1.2, k_y = 1.5, k_yaw = 1.5, vx_max = 0.2, vy_max = 0.1, vyaw_max = 0.8;
  } p;
  static constexpr f64 kSeenStale = 2.5;  // SEEN_STALE
  bool autonomous = false;
  // The newest look (mediad's media.ball.seen): whether it saw the ball, the ball's centre (world x,
  // y, real metres - what robotd's projection gives), when, its number.
  bool look_saw = false;
  f64 look_at_xy[2] = {0, 0}, look_t = -1, next_look = 0;
  u64 seq = 0, projected = 0;
  // Soccer's own: the remembered ball (world x, y) and when it was seen; the foot (1 left, -1
  // right, 0 none yet); facing it well enough to walk; in the kick spot (with the hysteresis); since
  // when settled in it, near it, getting ready (< 0: not); a kick asked this tick, and where the
  // ball was; the last kick that started, and where the ball was then; kicks since switched on.
  bool has_target = false;
  f64 target[2] = {0, 0}, target_seen = 0;
  i32 foot = 0;
  bool aligned = false, in_spot = false;
  f64 settled = -1, near = -1, ready = -1;
  i32 asked = 0;
  f64 asked_at[2] = {0, 0};
  bool has_kicked = false;
  f64 kicked_t = 0, kicked_at[2] = {0, 0};
  u32 kicks = 0;

  struct Drive {
    bool head = false, twist = false;
    f64 head_q[4] = {0, 0, 0, 0}, twist_v[3] = {0, 0, 0};
    const char* kick = nullptr;
    const char* phase = "";  // robot.state's soccer phase
    bool has_spot = false;
    f64 spot[2] = {0, 0};    // the ball's error from the kick spot (lining up)
  };
  static const char* foot_name(i32 f) { return f > 0 ? "left" : f < 0 ? "right" : ""; }
  static const char* foot_skill(i32 f) { return f > 0 ? "kick_left" : "kick_right"; }

  void forget_ball() {
    has_target = false;
    foot = 0;
    aligned = false;
    settled = near = ready = -1;
    in_spot = false;
  }
  /// Switching it on starts from nothing: no remembered ball, no foot, no kicks counted.
  void set_autonomous(bool on) {
    if (on == autonomous) return;
    autonomous = on;
    forget_ball();
    asked = 0;
    has_kicked = false;
    if (on) kicks = 0;
  }
  /// What became of the kick asked this tick: started, the ball is forgotten for the cooldown;
  /// refused, it stays tracked and the kick is asked again once it has settled again.
  void kick_outcome(bool started, f64 now) {
    if (!asked) return;
    if (started) {
      kicks += 1;
      has_kicked = true;
      kicked_t = now;
      kicked_at[0] = asked_at[0];
      kicked_at[1] = asked_at[1];
      has_target = false;
      foot = 0;
      aligned = false;
    }
    asked = 0;
    settled = near = ready = -1;
    in_spot = false;
  }
  /// Facing `bearing` well enough to walk: aligned below align_rad, and stays so until past twice that.
  bool align(f64 bearing) {
    const f64 off = std::fabs(bearing);
    aligned = aligned ? off <= 2.0 * p.align_rad : off <= p.align_rad;
    return aligned;
  }
  /// A look's answer: `saw` the ball, its centre at world (x, y). Each one is projected once.
  void sighting(bool saw, f64 x, f64 y, f64 now) {
    look_saw = saw;
    look_at_xy[0] = x;
    look_at_xy[1] = y;
    look_t = now;
    seq += 1;
  }
  /// The twist toward a ball at `ahead` (+x ahead, +y left), and the kick when it is time for one.
  void plan(const f64 ahead[2], bool driving, f64 now, Drive& d) {
    d.twist = true;
    d.twist_v[0] = d.twist_v[1] = d.twist_v[2] = 0;
    if (ready >= 0 && foot) {  // committed: stand still, head neutral, then kick
      if (!driving) { ready = -1; d.phase = "waiting for the policy"; return; }
      if (now - ready >= p.ready_s) { d.phase = "kicking"; d.kick = foot_skill(foot); return; }
      d.phase = "getting ready";
      return;
    }
    const f64 distance = kern::dm::hypot(ahead[0], ahead[1]);
    if (distance > p.approach_m) {
      d.phase = "approaching";
      foot = 0;
      settled = near = ready = -1;
      in_spot = false;
      const f64 bearing = kern::dm::atan2(ahead[1], ahead[0]);
      d.twist_v[2] = std::clamp(p.k_yaw * bearing, -p.vyaw_max, p.vyaw_max);
      d.twist_v[0] = align(bearing) ? std::clamp(p.k_x * (distance - p.kick_x_m), 0.0, p.vx_max) : 0.0;
      return;
    }
    if (!foot) foot = ahead[1] >= 0.0 ? 1 : -1;
    const f64 err[2] = {ahead[0] - p.kick_x_m, ahead[1] - static_cast<f64>(foot) * p.kick_y_m};
    d.has_spot = true;
    d.spot[0] = err[0];
    d.spot[1] = err[1];
    auto within = [&](f64 k) { return std::fabs(err[0]) <= k * p.tol_x_m && std::fabs(err[1]) <= k * p.tol_y_m; };
    in_spot = within(in_spot ? 2.0 : 1.0);
    if (within(2.0)) { if (near < 0) near = now; }
    else near = -1;
    // Near the spot for stall_s and still not in it: the last centimetres ask for a speed too small
    // for the gait to walk, and waiting longer will not get it there.
    const bool stalled = near >= 0 && now - near >= p.stall_s;
    if (in_spot || stalled) {
      if (settled < 0) settled = now;
      if (!driving) { d.phase = "waiting for the policy"; return; }
      if (p.kick && (now - settled >= p.settle_s || stalled)) { ready = now; d.phase = "getting ready"; return; }
      d.phase = "lining up";
      return;
    }
    settled = -1;
    d.phase = "lining up";
    // Aim the kicking foot's line at the ball, and only then step: forward to close the distance
    // (back a little, for a ball already under the beak), sideways for the last centimetres.
    const f64 aim = kern::dm::atan2(err[1], std::max(ahead[0], p.kick_x_m));
    d.twist_v[2] = std::clamp(p.k_yaw * aim, -p.vyaw_max, p.vyaw_max);
    if (!align(aim)) return;
    d.twist_v[0] = std::clamp(p.k_x * err[0], -p.vx_max / 2.0, p.vx_max);
    d.twist_v[1] = std::clamp(p.k_y * err[1], -p.vy_max, p.vy_max);
  }
  /// One tick: `pose` = the trunk's x, y, height (odometry, real metres) and heading; `in_trunk`
  /// turns a world vector into the trunk's frame; `neck` the head command's neck pitch; `driving`
  /// whether the policy walks the robot. False while switched off (nothing asked).
  template <class InTrunk>
  bool tick(const f64 pose[4], InTrunk in_trunk, f64 neck, bool driving, f64 now, Drive& out) {
    out = Drive{};
    if (!autonomous) return false;
    const bool fresh = look_t >= 0 && now - look_t < kSeenStale;
    const f64 floor_z = pose[2] > 0.05 ? 0.0 : pose[2] - micro_duck_standing_height();  // laser::floor_z
    const f64 plane = floor_z + p.floor_offset_m + p.ball_radius_m;
    // A kick in flight: ask for nothing, and forget the ball - it is about to be somewhere else.
    const bool kicking = has_kicked && now - kicked_t < p.cooldown_s;
    if (fresh && seq != projected) {
      projected = seq;
      if (!kicking && look_saw && kern::dm::hypot(look_at_xy[0] - pose[0], look_at_xy[1] - pose[1]) <= p.max_range_m) {
        has_target = true;
        target[0] = look_at_xy[0];
        target[1] = look_at_xy[1];
        target_seen = look_t;
      }
    }
    if (has_target) {
      const bool close = kern::dm::hypot(target[0] - pose[0], target[1] - pose[1]) <= p.approach_m;
      if (now - target_seen >= (close ? std::max(p.close_memory_s, p.memory_s) : p.memory_s)) forget_ball();
    }
    auto look = [&](const f64 at[2], f64 q[4]) {
      const f64 rel[3] = {at[0] - pose[0], at[1] - pose[1], plane - pose[2]};
      f64 t[3];
      in_trunk(rel, t);
      micro_duck_look_at(t, neck, q);
    };
    if (kicking) {
      out.phase = "kicking";
      if (p.head) { out.head = true; look(kicked_at, out.head_q); }
      return true;
    }
    if (!has_target) {
      out.phase = "searching";
      if (p.walk && p.search_vyaw != 0.0) { out.twist = true; out.twist_v[2] = p.search_vyaw; }
      return true;
    }
    const f64 wx = target[0] - pose[0], wy = target[1] - pose[1], c = kern::dm::cos(pose[3]), s = kern::dm::sin(pose[3]);
    const f64 ahead[2] = {wx * c + wy * s, -wx * s + wy * c};
    plan(ahead, driving, now, out);
    // Getting ready, the head goes neutral - where the kick network expects it - rather than
    // following the ball under the beak.
    if (ready >= 0) out.head = p.head;
    else if (p.head) { out.head = true; look(target, out.head_q); }
    if (out.kick) {
      asked = foot;
      asked_at[0] = target[0];
      asked_at[1] = target[1];
    }
    out.twist = out.twist && p.walk;
    return true;
  }
};

}  // namespace kern::game
