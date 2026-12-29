// The velocity recipe's task (velocity.cpp), for the tasks that build on it (velstand.cpp: Pollen's
// velstand recipe is make_microduck_velocity_env_cfg with more on top). Internal to the Lehrer.
#pragma once
#include <array>
#include <cmath>
#include <cstring>
#include <utility>

#include "kern/core/dmath.h"
#include "kern/game/walker.h"
#include "kern/lehrer/env.h"

namespace kern::lehrer::detail {

constexpr f32 kPhysicsDt = 0.005f;       // mjlab: timestep 0.005, decimation 4
constexpr i32 kPhysicsSteps = 4;         // physics steps per control tick
constexpr i32 kStepsPerEnv = 24;         // NUM_STEPS_PER_ENV: the curricula count env steps
constexpr i32 kLegs[10] = {0, 1, 2, 3, 4, 9, 10, 11, 12, 13};
constexpr i32 kNeck[4] = {5, 6, 7, 8};  // neck_pitch, head_pitch, head_yaw, head_roll
// variable_posture's std_standing / std_walking for the legs (hip_yaw, hip_roll, hip_pitch, knee,
// ankle), the pose reward's joints (leg joints only: neck and head follow head_pose).
constexpr f32 kStdStanding[5] = {0.1f, 0.05f, 0.15f, 0.15f, 0.1f};
constexpr f32 kStdWalking[5] = {0.3f, 0.05f, 0.4f, 0.4f, 0.25f};
// variable_posture_body_relaxed's std_body (microduck_velstand_env_cfg.py BODY_POSE_STD): standing with a
// body command active.
constexpr f32 kStdBody[5] = {0.1f, 0.25f, 0.4f, 0.4f, 0.3f};

// What the recipe draws from (settings() says these): the twist's ranges (m/s, m/s, rad/s) and how long it
// holds (s), the share that goes straight ahead, how long a head or body pose holds, the body pose's ranges
// (m, rad), the soles' friction, the start's yaw (rad) and height (m), the tilt that ends an episode.
constexpr f32 kTwist[3] = {0.4f, 0.3f, 1.0f}, kTwistHold[2] = {3, 8}, kForward = 0.2f, kPoseHold[2] = {2, 5};
constexpr f32 kBody[6] = {0.005f, 0.005f, 0.005f, 0.05f, 0.05f, 0.05f};
constexpr f32 kSoleFriction[2] = {0.7f, 1.3f}, kStartYaw = 3.14f, kStartHeight[2] = {0.12f, 0.13f}, kFallen = 70;

inline f32 square(f32 x) { return x * x; }

// A step curriculum: the value of the latest stage whose step (env steps) has passed.
struct Stage { i32 step; f32 value; };
template <std::size_t N>
inline f32 staged(const Stage (&stages)[N], i64 counter) {
  f32 v = stages[0].value;
  for (const Stage& s : stages) if (counter > s.step) v = s.value;
  return v;
}

// What a task built on this one changes in the velocity recipe's terms (velstand.cpp); the velocity
// recipe itself leaves each at its neutral value.
struct WalkGates {
  f32 action_rate_scale = 1;          // action_rate_l2 x this (action_rate_l2_fallen_scaled)
  f32 air_time_scale = 1;             // air_time x this (feet_air_time_upright: 0 while fallen)
  f32 head_bias_gate = -1;            // head_pose_bias's upright gate (< 0: none) on the error and the term
  bool body_relaxed = false;          // pose: a standing duck with an active body command takes kStdBody
  f32 upright_target[2] = {0, 0};     // upright: the gravity's x, y in the trunk's frame it is measured against
};

class VelocityTask : public Task {
 public:
  VelocityTask() {
    // microduck_velocity_env_cfg.py: pushes +-0.3 m/s every 3 to 6 s from the start; CoM ranges
    // start at +-3 mm (the curricula widen them); observation noise, encoder bias, IMU delay and
    // mounting error as Task::Noise has them.
    noise.push = 0.3f;
    noise.push_every_min = 3;
    noise.push_every_max = 6;
    noise.com = 0.003f;
    noise.head_com = 0.003f;
    for (i32 j = 0; j < kActions; ++j) {
      const game::MicroDuckJoint r = game::micro_duck_joint(j);
      // mjlab's soft joint limits: the range's middle +- half the range x soft_joint_pos_limit_factor
      // (0.9, MICRODUCK_WALK_ROBOT_CFG), relative to home as the probe's joints are.
      const f32 mid = 0.5f * (r.lower + r.upper), half = 0.5f * (r.upper - r.lower) * 0.9f;
      soft_lower_[j] = mid - half - r.home;
      soft_upper_[j] = mid + half - r.home;
    }
    progress(0);
  }

  std::string name() const override { return "velocity"; }
  f32 episode_seconds() const override { return 20; }
  bool gear_play() const override { return false; }
  // robot_walk.xml under FULL_COLLISION: the soles are its only colliding geoms. A duck lying on its
  // side has nothing to lie on - it sinks past 70 degrees and the episode ends, as in Pollen's training.
  game::DuckCollisions collisions() const override { return game::DuckCollisions::walking; }
  // The critic's extra (mjlab's critic terms the actor lacks): base_lin_vel (3), foot_height (2),
  // foot_air_time (2), foot_contact (2), foot_contact_forces (2 x 3, sign x log1p|f|).
  i32 privileged() const override { return 15; }

  std::vector<std::string> reward_terms() const override {
    return {"track_linear_velocity", "track_angular_velocity", "upright", "pose", "body_ang_vel", "angular_momentum",
            "dof_pos_limits", "action_rate_l2", "air_time", "foot_clearance", "foot_swing_height", "foot_slip",
            "self_collisions", "head_pose_tracking", "head_pose_bias"};
  }

  // The last stages (standing 25 %, the head's widest range) are reached at 2000 iterations.
  i32 curriculum_end() const override { return 2000; }

  void progress(i32 iteration) override {
    // mjlab runs the curricula at resets with common_step_counter (env steps): this iteration's
    // first step.
    const i64 counter = static_cast<i64>(iteration) * kStepsPerEnv + 1;
    static const Stage action_rate[] = {{0, -0.1f}, {500 * kStepsPerEnv, -0.2f}, {750 * kStepsPerEnv, -0.4f},
                                        {1000 * kStepsPerEnv, -0.6f}, {1250 * kStepsPerEnv, -0.8f}, {1500 * kStepsPerEnv, -1.0f}};
    static const Stage standing[] = {{0, 0.02f}, {500 * 24, 0.05f}, {750 * 24, 0.1f}, {1000 * 24, 0.15f}, {1500 * 24, 0.2f}, {2000 * 24, 0.25f}};
    static const Stage bias[] = {{0, 0.0f}, {600 * kStepsPerEnv, 1.0f}, {1000 * kStepsPerEnv, 2.0f}, {1500 * kStepsPerEnv, 3.0f}};
    static const Stage com[] = {{0, 0.003f}, {500 * 24, 0.005f}, {1000 * 24, 0.01f}, {1500 * 24, 0.015f}};
    static const Stage head_com[] = {{0, 0.003f}, {500 * 24, 0.005f}, {1000 * 24, 0.01f}};
    action_rate_weight_ = staged(action_rate, counter);
    rel_standing_ = staged(standing, counter);
    bias_weight_ = staged(bias, counter);
    noise.com = staged(com, counter);
    noise.head_com = staged(head_com, counter);
    // pose_command_range_curriculum: the latest stage whose step has been reached (>=).
    static const f32 head[5][4] = {{0.05f, 0.05f, 0.07f, 0.015f}, {0.17f, 0.17f, 0.21f, 0.047f}, {0.39f, 0.39f, 0.49f, 0.11f},
                                   {0.72f, 0.72f, 0.91f, 0.20f}, {1.10f, 1.10f, 1.40f, 0.31f}};
    static const i32 head_step[5] = {0, 500 * 24, 1000 * 24, 1500 * 24, 2000 * 24};
    i32 stage = 0;
    for (i32 i = 0; i < 5; ++i) if (counter >= head_step[i]) stage = i;
    std::memcpy(head_range_, head[stage], sizeof head_range_);
  }

  bool hold_command(const f32 twist[3]) override {
    held_ = true;
    for (i32 i = 0; i < 3; ++i) held_twist_[i] = twist[i];
    return true;
  }

  Start reset(Rng& rng) override {
    Start s;
    commands_ = Rng(rng.next());
    if (held_) {
      // A comparison run: as Pollen's infer_policy.py starts it (trunk origin at 0.125 m, level, x ahead).
      s.dz = 0.125f - game::micro_duck_standing_height();
    } else {
      // reset_base: yaw uniform in (-3.14, 3.14) rad, the trunk's origin at z in (0.12, 0.13) m, level.
      s.yaw = rng.uniform(-kStartYaw, kStartYaw) * (180.0f / 3.14159265f);
      s.dz = rng.uniform(kStartHeight[0], kStartHeight[1]) - game::micro_duck_standing_height();
      if (randomize) s.foot_friction = rng.uniform(kSoleFriction[0], kSoleFriction[1]);
    }
    for (i32 f = 0; f < 2; ++f) air_[f] = contact_[f] = 0, peak_[f] = 0;
    std::memset(ema_, 0, sizeof ema_);
    motion_ = game::GameWorld::WalkerMotion{};
    return s;
  }

  void started(game::GameWorld& world, game::ActorId duck) override {
    // The sensors as the reset leaves them (the air and contact times start at 0).
    world.walker_motion(duck, motion_);
  }

  void physics_step(game::GameWorld& world, game::ActorId duck) override {
    // The contact sensor feet_ground_contact with track_air_time, updated every physics step.
    if (!world.walker_motion(duck, motion_)) return;
    for (i32 f = 0; f < 2; ++f) {
      if (motion_.foot_contact[f]) { air_[f] = 0; ++contact_[f]; }
      else { contact_[f] = 0; ++air_[f]; }
    }
  }

  void command(f32 o[kObs], i32 step) override {
    // The command manager after each step (and at the reset): every term counts down its time and
    // resamples when it is up, then the twist's standing envs are zeroed (_update_command).
    if (held_) {
      for (i32 i = 0; i < 3; ++i) velocity_[i] = held_twist_[i];
      standing_ = false;
    } else if (step == 0) {
      resample_twist();
      resample_head();
      resample_body();
    } else {
      if ((twist_left_ -= kControlDt) <= 0) resample_twist();
      if ((head_left_ -= kControlDt) <= 0) resample_head();
      if ((body_left_ -= kControlDt) <= 0) resample_body();
    }
    for (i32 i = 0; i < 3; ++i) twist_[i] = standing_ ? 0.0f : velocity_[i];
    update_body();
    for (i32 i = 48; i < kObs; ++i) o[i] = 0;
    for (i32 i = 0; i < 3; ++i) o[48 + i] = twist_[i];
    for (i32 i = 0; i < 4; ++i) o[51 + i] = head_[i];
    for (i32 i = 0; i < 6; ++i) o[55 + i] = body_[i];
  }

  void privileged(const game::GameWorld::WalkerProbe&, f32* out) override {
    const game::GameWorld::WalkerMotion& m = motion_;
    out[0] = m.root_velocity.x; out[1] = m.root_velocity.y; out[2] = m.root_velocity.z;
    for (i32 f = 0; f < 2; ++f) {
      out[3 + f] = m.foot_clearance[f];
      out[5 + f] = static_cast<f32>(air_[f]) * kPhysicsDt;
      out[7 + f] = m.foot_contact[f] ? 1.0f : 0.0f;
      const f32 force[3] = {m.foot_force[f].x, m.foot_force[f].y, m.foot_force[f].z};
      for (i32 k = 0; k < 3; ++k)
        out[9 + 3 * f + k] = (force[k] > 0 ? 1.0f : force[k] < 0 ? -1.0f : 0.0f) * kern::dm::log1p(std::fabs(force[k]));
    }
  }

  f32 reward(const Tick& t, bool& terminal) override {
    begin_terms();
    walk_terms(t, WalkGates{});
    // fell_over: tilted beyond 70 degrees (acos(-g_z) > 70 deg) ends the episode (no reward of its own).
    terminal = t.probe.gravity.z > -kern::dm::cos(kFallen * 0.0174532925f);
    return sum_;
  }

  std::vector<std::pair<std::string, f32>> settings() const override {
    std::vector<std::pair<std::string, f32>> out{
        {"twist_x", kTwist[0]}, {"twist_y", kTwist[1]}, {"twist_yaw", kTwist[2]}, {"twist_hold_min", kTwistHold[0]}, {"twist_hold_max", kTwistHold[1]},
        {"standing", rel_standing_}, {"forward", kForward}, {"turn_in_place", turn_in_place_}, {"turn_in_place_min", turn_min_frac_},
        {"head_hold_min", kPoseHold[0]}, {"head_hold_max", kPoseHold[1]}, {"body_hold_min", kPoseHold[0]}, {"body_hold_max", kPoseHold[1]},
        {"sole_friction_min", kSoleFriction[0]}, {"sole_friction_max", kSoleFriction[1]}, {"start_yaw", kStartYaw},
        {"start_height_min", kStartHeight[0]}, {"start_height_max", kStartHeight[1]}, {"fallen_deg", kFallen}};
    for (i32 i = 0; i < 4; ++i) out.push_back({"head_" + std::to_string(i), head_range_[i]});
    for (i32 i = 0; i < 6; ++i) out.push_back({"body_" + std::to_string(i), kBody[i]});
    for (const auto& [name, weight] : weights()) out.push_back({std::string("reward ") + name, weight});
    return out;
  }

 protected:
  // The terms' weights as the curricula leave them: what walk_terms() multiplies with.
  std::array<std::pair<const char*, f32>, 15> weights() const {
    return {{{"track_linear_velocity", 2}, {"track_angular_velocity", 2}, {"upright", 2}, {"pose", 1}, {"body_ang_vel", -0.05f},
            {"angular_momentum", -0.02f}, {"dof_pos_limits", -1}, {"action_rate_l2", action_rate_weight_}, {"air_time", 3},
            {"foot_clearance", -2}, {"foot_swing_height", -0.25f}, {"foot_slip", -0.1f}, {"self_collisions", -1},
            {"head_pose_tracking", 2}, {"head_pose_bias", bias_weight_}}};
  }
  // mjlab's reward: sum(weight x term x dt), each term reported (Task::terms).
  void begin_terms() {
    terms.clear();
    sum_ = 0;
  }
  void add(const char* name, f32 weight, f32 value) {
    const f32 r = weight * value * kControlDt;
    terms.push_back({name, r});
    sum_ += r;
  }
  // A term of the walking recipe, its weight the one weights() says.
  void walk(const char* name, f32 value) {
    for (const auto& [term, weight] : weights())
      if (std::strcmp(term, name) == 0) return add(name, weight, value);
  }
  // The velocity recipe's terms, as `gates` leave them.
  void walk_terms(const Tick& t, const WalkGates& gates) {
    const auto& p = t.probe;
    const game::GameWorld::WalkerMotion& m = motion_;
    // The command the action was taken under (the manager resamples after the reward).
    const f32 total = std::sqrt(twist_[0] * twist_[0] + twist_[1] * twist_[1]) + std::fabs(twist_[2]);
    const f32 moving = total > 0.01f ? 1.0f : 0.0f;  // command_threshold 0.01 (air time, feet)

    // track_linear_velocity (std^2 0.1) and track_angular_velocity (std^2 0.5), the trunk's origin in
    // its own frame.
    const Vec3 v = m.root_velocity, w = m.root_spin;
    walk("track_linear_velocity", kern::dm::exp(-(square(twist_[0] - v.x) + square(twist_[1] - v.y) + v.z * v.z) / 0.1f));
    walk("track_angular_velocity", kern::dm::exp(-(square(twist_[2] - w.z) + w.x * w.x + w.y * w.y) / 0.5f));
    // upright (std^2 0.05): gravity in trunk_base's frame.
    walk("upright", kern::dm::exp(-(square(p.gravity.x - gates.upright_target[0]) + square(p.gravity.y - gates.upright_target[1])) / 0.05f));
    // pose: variable_posture on the leg joints; standing below walking_threshold 0.01 (the running
    // std is the walking one).
    {
      const f32* stds = total < 0.01f ? (gates.body_relaxed ? kStdBody : kStdStanding) : kStdWalking;
      f32 e = 0;
      for (i32 i = 0; i < 10; ++i) e += square(p.joint[kLegs[i]]) / square(stds[i % 5]);
      walk("pose", kern::dm::exp(-e / 10.0f));
    }
    // body_ang_vel: the trunk's turning about the world's x and y.
    walk("body_ang_vel", p.spin.x * p.spin.x + p.spin.y * p.spin.y);
    // angular_momentum: |L|^2 (root_angmom).
    const Vec3 L = m.angular_momentum;
    walk("angular_momentum", L.x * L.x + L.y * L.y + L.z * L.z);
    // dof_pos_limits: how far each joint is beyond its soft limits.
    {
      f32 out = 0;
      for (i32 j = 0; j < kActions; ++j) out += max_of(0.0f, soft_lower_[j] - p.joint[j]) + max_of(0.0f, p.joint[j] - soft_upper_[j]);
      walk("dof_pos_limits", out);
    }
    // action_rate_l2, its weight ramped -0.1 -> -1.0 by iteration 1500.
    {
      f32 rate = 0;
      for (i32 j = 0; j < kActions; ++j) rate += square(t.action[j] - t.previous_action[j]);
      walk("action_rate_l2", rate * gates.action_rate_scale);
    }
    // air_time: per foot, its current air time in (0.125, 0.300) s, while commanded to move.
    {
      f32 in_range = 0;
      for (i32 f = 0; f < 2; ++f) {
        const f32 air = static_cast<f32>(air_[f]) * kPhysicsDt;
        in_range += air > 0.125f && air < 0.300f ? 1.0f : 0.0f;
      }
      walk("air_time", in_range * moving * gates.air_time_scale);
    }
    // foot_clearance: |height - 0.02| weighted by the foot's speed over the ground, while moving.
    // foot_slip: the foot's squared speed over the ground while in contact, while moving.
    // foot_swing_height: at a landing (contact within the last control step), (peak / 0.02 - 1)^2 of
    // the highest the foot was in the air (sampled at the control rate, as mjlab's reward does).
    {
      f32 clearance = 0, slip = 0, swing = 0;
      for (i32 f = 0; f < 2; ++f) {
        const f32 speed = kern::dm::hypot(m.foot_velocity[f].x, m.foot_velocity[f].y);
        clearance += std::fabs(m.foot_clearance[f] - 0.02f) * speed;
        if (m.foot_contact[f]) slip += speed * speed;
        if (!m.foot_contact[f]) peak_[f] = max_of(peak_[f], m.foot_clearance[f]);
        const bool first_contact = contact_[f] > 0 && contact_[f] <= kPhysicsSteps;
        if (first_contact) {
          swing += square(peak_[f] / 0.02f - 1.0f);
          peak_[f] = 0;
        }
      }
      walk("foot_clearance", clearance * moving);
      walk("foot_swing_height", swing * moving);
      walk("foot_slip", slip * moving);
    }
    // self_collisions: contacts among its own parts (the sensor's found).
    walk("self_collisions", static_cast<f32>(m.self_contacts));
    // head_pose_tracking (std 0.5): mean over the four neck/head joints of exp(-(err / std)^2).
    // head_pose_bias: -mean |EMA(err)|, tau 1 s, zeroed at the episode's first step.
    {
      // (with an upright gate, the gate scales the error that feeds the average, and the term)
      f32 track = 0, bias = 0;
      const f32 alpha = kControlDt / 1.0f, gate = gates.head_bias_gate < 0 ? 1.0f : gates.head_bias_gate;
      for (i32 i = 0; i < 4; ++i) {
        const f32 err = p.joint[kNeck[i]] - head_[i];
        track += kern::dm::exp(-square(err / 0.5f));
        if (t.step <= 1) ema_[i] = 0;
        ema_[i] = (1 - alpha) * ema_[i] + alpha * err * gate;
        bias += std::fabs(ema_[i]);
      }
      walk("head_pose_tracking", track / 4.0f);
      walk("head_pose_bias", -bias / 4.0f * gate);
    }
  }

  void resample_twist() {
    // UniformVelocityCommand._resample_command (rel_heading_envs 0, rel_world_envs 0,
    // rel_forward_envs 0.2: microduck keeps the base's) and VelocityCommandCommandOnly's
    // turn-in-place envs (15 %, |wz| in [0.4, 1.0] rad/s).
    note_varied("twist_command");
    for (i32 i = 0; i < 3; ++i) velocity_[i] = commands_.uniform(-kTwist[i], kTwist[i]);
    standing_ = commands_.uniform() <= rel_standing_;
    if (commands_.uniform() <= kForward) {
      note_varied("forward_env");
      velocity_[0] = max_of(std::fabs(velocity_[0]), 0.3f);
      velocity_[1] = velocity_[2] = 0;
    }
    if (commands_.uniform() < turn_in_place_) {
      note_varied("turn_in_place_env");
      velocity_[0] = velocity_[1] = 0;
      const f32 sign = commands_.uniform() < 0.5f ? -1.0f : 1.0f;
      velocity_[2] = sign * commands_.uniform(turn_min_frac_ * kTwist[2], kTwist[2]);
      standing_ = false;
    }
    if (standing_) note_varied("standing_env");
    twist_left_ = commands_.uniform(kTwistHold[0], kTwistHold[1]);
  }
  void resample_head() {
    // UniformPoseCommand (zero_command_prob 0): each dim uniform in its current range, 2 to 5 s.
    note_varied("head_command");
    for (i32 i = 0; i < 4; ++i) head_[i] = commands_.uniform(-head_range_[i], head_range_[i]);
    head_left_ = commands_.uniform(kPoseHold[0], kPoseHold[1]);
  }
  // After the twist's update, every step (a body command that depends on the twist: velstand's).
  virtual void update_body() {}
  virtual void resample_body() {
    // The body pose command (x, y, z, roll, pitch, yaw): kept small and its reward weighs 0 in the
    // velocity recipe; it is in the observation for the runtime's layout.
    note_varied("body_command");
    for (i32 i = 0; i < 6; ++i) body_[i] = commands_.uniform(-kBody[i], kBody[i]);
    body_left_ = commands_.uniform(kPoseHold[0], kPoseHold[1]);
  }

  f32 sum_ = 0;
  // rel_turn_in_place_envs and turn_in_place_min_frac (of the yaw range, 1 rad/s): VelocityCommandCommandOnly.
  f32 turn_in_place_ = 0.15f, turn_min_frac_ = 0.4f;
  Rng commands_;
  bool held_ = false;
  f32 held_twist_[3] = {};
  f32 velocity_[3] = {}, twist_[3] = {}, head_[4] = {}, body_[6] = {};
  bool standing_ = false;
  f32 twist_left_ = 0, head_left_ = 0, body_left_ = 0;
  f32 rel_standing_ = 0.02f, action_rate_weight_ = -0.1f, bias_weight_ = 0;
  f32 head_range_[4] = {};
  f32 soft_lower_[kActions] = {}, soft_upper_[kActions] = {};
  game::GameWorld::WalkerMotion motion_;
  i32 air_[2] = {}, contact_[2] = {};  // physics steps in the air / in contact (current_*_time / 0.005)
  f32 peak_[2] = {};
  f32 ema_[4] = {};
};

}  // namespace kern::lehrer::detail
