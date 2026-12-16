// Pollen's stand-up recipe in Kern (env.h: make_standup_task; docs/lehrer.md, "standup"): the task
// of microduck_rl's make_microduck_standup_env_cfg (flat ground, Mjlab-StandUp-Flat-MicroDuck) on
// mjlab 1.3.0's velocity task - the network Pollen's runtime calls alpha_stand: from sitting, from
// lying on its front or its back, and from standing, to the standing pose, gently; then it holds the
// trunk where the body command asks. Every reward term with Pollen's formula, weight and parameters,
// its starts (set_random_ground_state), its commands, its curricula. No episode ends early: the
// recipe drops fell_over. Sources (microduck_rl b02fdea, mjlab 1.3.0):
//   mjlab_microduck/tasks/microduck_standup_env_cfg.py, mdp.py (set_random_ground_state,
//   pose_target_match, pose_l1_penalty, height_target_gaussian, height_l1_penalty,
//   com_upward_velocity, trunk_vertical_accel_penalty, body_ang_vel_at_height, body_upright_linear,
//   upright_gaussian_at_height, standing_composite_score, body_pose_tracking_locomotion,
//   joint_torque_rate_l2, head_pose_tracking, head_pose_bias_penalty, UniformPoseCommand, the curricula)
//   mjlab/tasks/velocity/velocity_env_cfg.py, mdp/velocity_command.py, mdp/rewards.py
// mjlab's reward is sum(weight x term x dt), dt the control step (0.02 s).
//
// The robot is the recipe's: MICRODUCK_STANDUP_ROBOT_CFG, robot_groundcontact.xml through mjlab's
// FULL_COLLISION (game::DuckCollisions::standup) - the soles and eight printed parts touch the floor and
// each other, the servo housings are visual only. tools/referenz/kollisionen.py --standup holds Kern's
// duck against that model part for part (docs/walker.md). A duck lying on a housing is the velstand
// recipe's matter: it trains on robot_allcollisions.xml, its expert for getting up is this network.
// The rewards are checked against Pollen's simulator, term for term: tools/referenz/aufstehen_soll.py
// (docs/referenzvergleich.md, "Die Belohnungen des Aufstehrezepts").
#include <cmath>
#include <cstring>

#include "kern/core/dmath.h"
#include "kern/game/walker.h"
#include "kern/lehrer/checkpoint.h"
#include "kern/lehrer/env.h"

namespace kern::lehrer {
namespace {

constexpr f32 kPhysicsDt = 0.005f;  // mjlab: timestep 0.005, decimation 4
constexpr i32 kStepsPerEnv = 24;    // num_steps_per_env: the curricula count env steps
constexpr i32 kLegs[10] = {0, 1, 2, 3, 4, 9, 10, 11, 12, 13};
constexpr i32 kNeck[4] = {5, 6, 7, 8};  // neck_pitch, head_pitch, head_yaw, head_roll
constexpr f32 kSitZ = 0.060f;    // SIT_Z: the trunk's height sitting
constexpr f32 kStandZ = 0.115f;  // STAND_Z: the trunk's height standing at home
constexpr f32 kPi = 3.14159265f;
constexpr f32 kDeg = kPi / 180.0f;
// SITTING_JOINT_OVERRIDES: the sit keyframe's joints that are not at home (MJCF angles).
struct Override { i32 joint; f32 angle; };
constexpr Override kSitting[8] = {{1, 0.0f}, {2, -0.4079f}, {3, 1.35f}, {4, 0.0f}, {10, 0.0f}, {11, 0.4079f}, {12, -1.35f}, {13, 0.0f}};

f32 square(f32 x) { return x * x; }
f32 smoothstep(f32 t) {
  t = clamp(t, 0.0f, 1.0f);
  return t * t * (3.0f - 2.0f * t);
}

// A step curriculum: the value of the latest stage whose step (env steps) has passed (reward_weight,
// com_range_curriculum, push_curriculum: common_step_counter > step).
struct Stage { i32 step; f32 value; };
template <std::size_t N>
f32 staged(const Stage (&stages)[N], i64 counter) {
  f32 v = stages[0].value;
  for (const Stage& s : stages) if (counter > s.step) v = s.value;
  return v;
}
// The latest stage whose step has been reached (event_param_curriculum,
// pose_command_range_curriculum: common_step_counter >= step).
template <std::size_t N>
i32 reached(const i32 (&steps)[N], i64 counter) {
  i32 stage = 0;
  for (i32 i = 0; i < static_cast<i32>(N); ++i) if (counter >= steps[i]) stage = i;
  return stage;
}

class StandupTask final : public Task {
 public:
  StandupTask(i32 start, bool plain, game::DuckCollisions collisions, bool gear_play)
      : held_start_(start), plain_(plain), collisions_(collisions), gear_play_(gear_play) {
    // microduck_standup_env_cfg.py: observation noise, encoder bias, IMU delay and mounting error as
    // Task::Noise has them (matched to the velocity env); shoves every 3 to 6 s, their strength and
    // the CoM ranges by the curricula (progress).
    noise.push_every_min = 3;
    noise.push_every_max = 6;
    for (i32 j = 0; j < kActions; ++j) {
      const game::MicroDuckJoint r = game::micro_duck_joint(j);
      home_[j] = r.home;
      // mjlab's soft joint limits: the range's middle +- half the range x soft_joint_pos_limit_factor
      // (0.9, MICRODUCK_STANDUP_ROBOT_CFG), relative to home as the probe's joints are.
      const f32 mid = 0.5f * (r.lower + r.upper), half = 0.5f * (r.upper - r.lower) * 0.9f;
      soft_lower_[j] = mid - half - r.home;
      soft_upper_[j] = mid + half - r.home;
    }
    progress(0);
  }

  std::string name() const override { return "standup"; }
  f32 episode_seconds() const override { return 6; }  // EPISODE_LENGTH_S
  bool gear_play() const override { return gear_play_; }  // Mjlab-StandUp-Flat-MicroDuck: no backlash model
  game::DuckCollisions collisions() const override { return collisions_; }
  // The critic's extra (mjlab's critic terms the actor lacks; the recipe drops foot_height):
  // base_lin_vel (3), foot_air_time (2), foot_contact (2), foot_contact_forces (2 x 3, sign x log1p|f|).
  i32 privileged() const override { return 13; }

  std::vector<std::string> reward_terms() const override {
    return {"pose_stand_legs", "head_pose_tracking", "head_pose_bias", "pose_stand_l1", "height_stand", "height_stand_sharp",
            "height_stand_l1", "com_upward_velocity", "gentle_rise", "arrival_damping", "upright_linear", "upright_sharp",
            "standing_composite", "body_pose_tracking", "action_rate_l2", "joint_torque_rate_l2", "body_ang_vel",
            "angular_momentum", "dof_pos_limits", "self_collisions"};
  }

  // The last stages (the body command's full range, the refinements' final weights) begin at 4000.
  i32 curriculum_end() const override { return 4000; }

  // (gentle_rise's trunk speed and joint_torque_rate_l2's torques before: kept across a reset, as the recipe's)
  std::vector<u8> carried() const override {
    checkpoint::Writer w;
    w.scalar(previous_vz_);
    w.vector(std::vector<f32>(previous_torque_, previous_torque_ + kActions));
    w.scalar(u8{have_vz_}); w.scalar(u8{have_torque_});
    return std::move(w.bytes);
  }
  bool carry(const u8* data, std::size_t size) override {
    checkpoint::Reader r{data, size};
    std::vector<f32> torque;
    u8 vz = 0, tq = 0;
    if (!r.scalar(previous_vz_) || !r.vector(torque, kActions) || torque.size() != kActions || !r.scalar(vz) || !r.scalar(tq) || !r.end()) return false;
    std::memcpy(previous_torque_, torque.data(), sizeof previous_torque_);
    have_vz_ = vz != 0;
    have_torque_ = tq != 0;
    return true;
  }

  void progress(i32 iteration) override {
    // mjlab runs the curricula at resets with common_step_counter (env steps): this iteration's
    // first step.
    const i64 counter = static_cast<i64>(iteration) * kStepsPerEnv + 1;
    const i32 k = kStepsPerEnv;
    static const Stage action_rate[] = {{0, -0.1f}, {500 * k, -0.2f}, {750 * k, -0.4f}, {1000 * k, -0.6f}, {1250 * k, -0.8f}, {1500 * k, -1.0f}};
    static const Stage arrival[] = {{0, 0.0f}, {3000 * k, -0.025f}, {4000 * k, -0.05f}};
    static const Stage bias[] = {{0, 0.0f}, {3000 * k, 0.5f}, {4000 * k, 1.5f}};
    static const Stage torque_rate[] = {{0, 0.0f}, {3000 * k, -1e-3f}};
    static const Stage body_tracking[] = {{0, 0.0f}, {2500 * k, 1.5f}, {3000 * k, 3.0f}, {4000 * k, 4.0f}};
    static const Stage height_sharp[] = {{0, 1.0f}, {3000 * k, 0.5f}, {4000 * k, 0.2f}};
    static const Stage upright_sharp[] = {{0, 1.5f}, {3000 * k, 1.0f}, {4000 * k, 0.5f}};
    static const Stage composite[] = {{0, 3.75f}, {3000 * k, 2.5f}, {4000 * k, 1.5f}};
    static const Stage push[] = {{0, 0.0f}, {500 * k, 0.08f}, {1000 * k, 0.3f}};
    static const Stage com[] = {{0, 0.003f}, {500 * k, 0.005f}, {1000 * k, 0.01f}, {1500 * k, 0.015f}};
    static const Stage head_com[] = {{0, 0.003f}, {500 * k, 0.005f}, {1000 * k, 0.01f}};
    action_rate_weight_ = staged(action_rate, counter);
    arrival_weight_ = staged(arrival, counter);
    bias_weight_ = staged(bias, counter);
    torque_rate_weight_ = staged(torque_rate, counter);
    body_weight_ = staged(body_tracking, counter);
    height_sharp_weight_ = staged(height_sharp, counter);
    upright_sharp_weight_ = staged(upright_sharp, counter);
    composite_weight_ = staged(composite, counter);
    noise.push = staged(push, counter);
    noise.com = staged(com, counter);
    noise.head_com = staged(head_com, counter);
    // ground_state_mix: standing and sitting first, then lying on its front, on its back last.
    static const i32 mix_step[4] = {0, 600 * k, 1500 * k, 2500 * k};
    static const f32 mix[4][4] = {  // face down, face up, sitting, standing
        {0.20f, 0.00f, 0.40f, 0.40f}, {0.35f, 0.10f, 0.30f, 0.25f}, {0.30f, 0.25f, 0.25f, 0.20f}, {0.30f, 0.35f, 0.20f, 0.15f}};
    std::memcpy(mix_, mix[reached(mix_step, counter)], sizeof mix_);
    // head_pose_range (as the velocity recipe's).
    static const i32 head_step[5] = {0, 500 * k, 1000 * k, 1500 * k, 2000 * k};
    static const f32 head[5][4] = {{0.05f, 0.05f, 0.07f, 0.015f}, {0.17f, 0.17f, 0.21f, 0.047f}, {0.39f, 0.39f, 0.49f, 0.11f},
                                   {0.72f, 0.72f, 0.91f, 0.20f}, {1.10f, 1.10f, 1.40f, 0.31f}};
    std::memcpy(head_range_, head[reached(head_step, counter)], sizeof head_range_);
    // body_pose_range: (x, y, z, roll, pitch, yaw) as (low, high); x, y and yaw stay at their small
    // "alive" ranges, z is asymmetric (more room to crouch than to stretch), the angles reach 15 deg.
    static const i32 body_step[4] = {0, 2500 * k, 3000 * k, 4000 * k};
    static const f32 body_z[4][2] = {{-0.005f, 0.005f}, {-0.010f, 0.005f}, {-0.018f, 0.008f}, {-0.04f, 0.030f}};
    static const f32 body_angle[4] = {0.05f, 8 * kDeg, 12 * kDeg, 15 * kDeg};
    const i32 b = reached(body_step, counter);
    const f32 lo[6] = {-0.005f, -0.005f, body_z[b][0], -body_angle[b], -body_angle[b], -0.05f};
    const f32 hi[6] = {0.005f, 0.005f, body_z[b][1], body_angle[b], body_angle[b], 0.05f};
    std::memcpy(body_lo_, lo, sizeof lo);
    std::memcpy(body_hi_, hi, sizeof hi);
  }

  Start reset(Rng& rng) override {
    Start s;
    commands_ = Rng(rng.next());
    // set_random_ground_state. The start's family by the curriculum's mix, or the one held (the
    // evaluation's: 0 on its front, 1 on its back, 2 sitting, 3 standing, 4 on its side).
    const f32 total = mix_[0] + mix_[1] + mix_[2] + mix_[3];
    const f32 u = rng.uniform();
    i32 family = u < mix_[0] / total ? 0 : u < (mix_[0] + mix_[1]) / total ? 1 : u < (mix_[0] + mix_[1] + mix_[2]) / total ? 2 : 3;
    const bool side = held_start_ == 4;
    if (held_start_ >= 0) family = side ? 1 : held_start_;
    note_varied(family == 0 ? "start_face_down" : family == 1 ? "start_face_up" : family == 2 ? "start_sitting" : "start_standing");
    const f32 yaw = held_start_ >= 0 && !randomize ? 0.0f : rng.uniform(-kPi, kPi);
    const f32 cy = kern::dm::cos(yaw * 0.5f), sy = kern::dm::sin(yaw * 0.5f);
    const f32 h = 0.70710678f;
    f32 q[4];  // (w, x, y, z), as the recipe writes it into qpos
    f32 z;
    if (family == 0) {  // belly to the floor: pitched +90 degrees
      const f32 fd[4] = {h * cy, -h * sy, h * cy, h * sy};
      std::memcpy(q, fd, sizeof q);
      z = rng.uniform(0.05f, 0.09f);  // prone_z
    } else if (family == 1) {  // back to the floor: pitched -90 degrees, rolled up to 90 degrees to a side
      const f32 w = h * cy, x = h * sy, y = -h * cy, zz = h * sy;
      const f32 theta = side ? 90 * kDeg : held_start_ >= 0 && !randomize ? 0.0f : rng.uniform(-90 * kDeg, 90 * kDeg);  // face_up_roll_max
      const f32 ct = kern::dm::cos(theta * 0.5f), st = kern::dm::sin(theta * 0.5f);
      const f32 fu[4] = {w * ct - zz * st, x * ct + y * st, y * ct - x * st, w * st + zz * ct};
      std::memcpy(q, fu, sizeof q);
      z = rng.uniform(0.05f, 0.09f);
    } else {  // sitting and standing: upright, tilted up to 10 degrees (sitting_tilt_max)
      const bool tilt = !(held_start_ >= 0 && !randomize);
      const f32 pitch = tilt ? rng.uniform(-10 * kDeg, 10 * kDeg) : 0.0f, roll = tilt ? rng.uniform(-10 * kDeg, 10 * kDeg) : 0.0f;
      const f32 cp = kern::dm::cos(pitch * 0.5f), sp = kern::dm::sin(pitch * 0.5f);
      const f32 cr = kern::dm::cos(roll * 0.5f), sr = kern::dm::sin(roll * 0.5f);
      const f32 up[4] = {cr * cp * cy + sr * sp * sy, sr * cp * cy - cr * sp * sy, cr * sp * cy + sr * cp * sy, cr * cp * sy - sr * sp * cy};
      std::memcpy(q, up, sizeof q);
      z = family == 2 ? rng.uniform(0.05f, 0.09f) : rng.uniform(0.11f, 0.12f);  // sitting_z, standing_z
    }
    s.posed = true;
    s.rotation = Quat{q[1], q[2], q[3], q[0]};
    s.dz = z - game::micro_duck_standing_height();
    if (family == 2) {
      // The sit keyframe, each servo joint off by a normal draw (sitting_joint_noise_std 0.12 rad).
      for (const Override& o : kSitting) s.joints[o.joint] = o.angle - home_[o.joint];
      if (!(held_start_ >= 0 && !randomize))
        for (i32 j = 0; j < kActions; ++j) s.joints[j] += 0.12f * rng.normal();
    }
    if (randomize) s.foot_friction = rng.uniform(0.7f, 1.3f);  // foot_friction: (0.7, 1.3) on the soles
    for (i32 f = 0; f < 2; ++f) air_[f] = 0;
    motion_ = game::GameWorld::WalkerMotion{};
    return s;
  }

  void started(game::GameWorld& world, game::ActorId duck) override { world.walker_motion(duck, motion_); }

  void physics_step(game::GameWorld& world, game::ActorId duck) override {
    // The contact sensor feet_ground_contact with track_air_time, updated every physics step.
    if (!world.walker_motion(duck, motion_)) return;
    for (i32 f = 0; f < 2; ++f) air_[f] = motion_.foot_contact[f] ? 0 : air_[f] + 1;
  }

  void command(f32 o[kObs], i32 step) override {
    if (step == 0) {
      resample_twist();
      resample_head();
      resample_body();
    } else {
      if ((twist_left_ -= kControlDt) <= 0) resample_twist();
      if ((head_left_ -= kControlDt) <= 0) resample_head();
      if ((body_left_ -= kControlDt) <= 0) resample_body();
    }
    for (i32 i = 48; i < kObs; ++i) o[i] = 0;
    if (plain_) {  // (an evaluation's plain stand: no twist, the head at home, the body at its nominal pose)
      for (f32& v : twist_) v = 0;
      for (f32& v : head_) v = 0;
      for (f32& v : body_) v = 0;
    }
    for (i32 i = 0; i < 3; ++i) o[48 + i] = standing_ ? 0.0f : twist_[i];
    for (i32 i = 0; i < 4; ++i) o[51 + i] = head_[i];
    for (i32 i = 0; i < 6; ++i) o[55 + i] = body_[i];
  }

  void privileged(const game::GameWorld::WalkerProbe&, f32* out) override {
    const game::GameWorld::WalkerMotion& m = motion_;
    out[0] = m.root_velocity.x; out[1] = m.root_velocity.y; out[2] = m.root_velocity.z;
    for (i32 f = 0; f < 2; ++f) {
      out[3 + f] = static_cast<f32>(air_[f]) * kPhysicsDt;
      out[5 + f] = m.foot_contact[f] ? 1.0f : 0.0f;
      const f32 force[3] = {m.foot_force[f].x, m.foot_force[f].y, m.foot_force[f].z};
      for (i32 k = 0; k < 3; ++k)
        out[7 + 3 * f + k] = (force[k] > 0 ? 1.0f : force[k] < 0 ? -1.0f : 0.0f) * kern::dm::log1p(std::fabs(force[k]));
    }
  }

  f32 reward(const Tick& t, bool& terminal) override {
    terms.clear();
    f32 sum = 0;
    auto add = [&](const char* name, f32 weight, f32 value) {
      const f32 r = weight * value * kControlDt;
      terms.push_back({name, r});
      sum += r;
    };
    const auto& p = t.probe;
    const game::GameWorld::WalkerMotion& m = motion_;
    const bool fresh = t.length <= 1;  // episode_length_buf <= 1: the episode's first step
    // What the terms read of the trunk (root_link_*_w): its height over the floor, how far it is from
    // upright (1 - cos(tilt) x 2 = 2 (qx^2 + qy^2), as the recipe takes it from the quaternion), its
    // origin's vertical speed in the world.
    const f32 z = p.position.z;
    const f32 tilt_sq = 2.0f * (p.rotation.x * p.rotation.x + p.rotation.y * p.rotation.y);
    const f32 cos_tilt = 1.0f - tilt_sq;
    const f32 tilt_deg = kern::dm::acos(clamp(cos_tilt, -1.0f, 1.0f)) / kDeg;
    const f32 vz = p.rotation.rotate(m.root_velocity).z;
    f32 leg_abs = 0, leg_sq = 0, leg_match = 0;
    for (i32 i : kLegs) {
      leg_abs += std::fabs(p.joint[i]);
      leg_sq += square(p.joint[i]);
      leg_match += kern::dm::exp(-square(p.joint[i] / 0.5f));
    }

    // pose_stand_legs (std 0.5): the legs at home; pose_stand_l1: its L1 twin (a gradient far from home).
    add("pose_stand_legs", 2.0f, leg_match / 10.0f);
    add("pose_stand_l1", 1.25f, -leg_abs / 10.0f);
    // head_pose_tracking (std 0.5): mean over the four neck/head joints of exp(-(err / std)^2).
    // head_pose_bias: -mean |EMA(err)| (tau 1 s), the error and the term gated to a duck that is up
    // (height 0.09 .. 0.11 m, tilt 45 .. 20 degrees): lying and rising cost nothing.
    {
      const f32 gate = smoothstep((z - 0.09f) / (0.11f - 0.09f)) * smoothstep((45.0f - tilt_deg) / (45.0f - 20.0f));
      const f32 alpha = kControlDt / 1.0f;
      f32 track = 0, bias = 0;
      for (i32 i = 0; i < 4; ++i) {
        const f32 err = p.joint[kNeck[i]] - head_[i];
        track += kern::dm::exp(-square(err / 0.5f));
        if (fresh) ema_[i] = 0;
        ema_[i] = (1 - alpha) * ema_[i] + alpha * err * gate;
        bias += std::fabs(ema_[i]);
      }
      add("head_pose_tracking", 0.75f, track / 4.0f);
      add("head_pose_bias", bias_weight_, -bias / 4.0f * gate);
    }
    // The trunk's height: a wide and a sharp Gaussian about STAND_Z, and the L1 that makes sitting cost.
    add("height_stand", 1.0f, kern::dm::exp(-square((z - kStandZ) / 0.04f)));
    add("height_stand_sharp", height_sharp_weight_, kern::dm::exp(-square((z - kStandZ) / 0.015f)));
    add("height_stand_l1", 7.5f, -std::fabs(z - kStandZ));
    // com_upward_velocity: rising, while below 0.125 m.
    add("com_upward_velocity", 0.75f, z < 0.125f ? max_of(vz, 0.0f) : 0.0f);
    // gentle_rise: -|a_z|, the trunk's vertical acceleration over the control step (0 at an episode's
    // first step; the speed before it carries over, as the recipe's does).
    {
      if (!have_vz_) previous_vz_ = vz, have_vz_ = true;
      const f32 a = fresh ? 0.0f : (vz - previous_vz_) / kControlDt;
      previous_vz_ = vz;
      add("gentle_rise", 0.005f, -std::fabs(a));
    }
    // arrival_damping: the trunk's turning about the world's x and y once it is up (height 0.09 .. 0.11 m,
    // tilt 45 .. 20 degrees); its weight comes in at iteration 3000.
    const f32 turning = p.spin.x * p.spin.x + p.spin.y * p.spin.y;
    add("arrival_damping", arrival_weight_, turning * smoothstep((z - 0.09f) / (0.11f - 0.09f)) * smoothstep((45.0f - tilt_deg) / (45.0f - 20.0f)));
    // upright_linear: cos(tilt), -1 upside down .. 1 upright. upright_sharp (std 0.3): a Gaussian of
    // the tilt, counted the more the higher the trunk is between SIT_Z and STAND_Z.
    add("upright_linear", 1.5f, cos_tilt);
    add("upright_sharp", upright_sharp_weight_, kern::dm::exp(-tilt_sq / square(0.3f)) * smoothstep((z - kSitZ) / (kStandZ - kSitZ)));
    // standing_composite: height x upright x leg pose - all three at once, or little.
    add("standing_composite", composite_weight_,
        kern::dm::exp(-square((z - kStandZ) / 0.04f)) * kern::dm::exp(-tilt_sq / square(0.40f)) * kern::dm::exp(-(leg_sq / 10.0f) / square(0.40f)));
    // body_pose_tracking: the trunk's height, roll and pitch against the body command (z std 1 cm,
    // angles 5 degrees; x, y and yaw are not tracked); its weight comes in at iteration 2500.
    {
      const Quat r = p.rotation;
      const f32 roll = kern::dm::atan2(2.0f * (r.w * r.x + r.y * r.z), 1.0f - 2.0f * (r.x * r.x + r.y * r.y));
      const f32 pitch = kern::dm::asin(clamp(2.0f * (r.w * r.y - r.z * r.x), -1.0f, 1.0f));
      const f32 rz = kern::dm::exp(-square((z - (kStandZ + body_[2])) / 0.01f));
      const f32 rr = kern::dm::exp(-square((roll - body_[3]) / (5 * kDeg)));
      const f32 rp = kern::dm::exp(-square((pitch - body_[4]) / (5 * kDeg)));
      add("body_pose_tracking", body_weight_, (rz + rr + rp) / 3.0f);
    }
    // action_rate_l2, its weight ramped -0.1 -> -1.0 by iteration 1500.
    {
      f32 rate = 0;
      for (i32 j = 0; j < kActions; ++j) rate += square(t.action[j] - t.previous_action[j]);
      add("action_rate_l2", action_rate_weight_, rate);
    }
    // joint_torque_rate_l2: the change of each actuator's torque over the control step (the first
    // call of all gives 0; after that the torque before carries over resets, as the recipe's does).
    {
      f32 rate = 0;
      if (have_torque_)
        for (i32 j = 0; j < kActions; ++j) rate += square(p.servo_motor[j] - previous_torque_[j]);
      std::memcpy(previous_torque_, p.servo_motor, sizeof previous_torque_);
      have_torque_ = true;
      add("joint_torque_rate_l2", torque_rate_weight_, rate);
    }
    // body_ang_vel, angular_momentum, dof_pos_limits, self_collisions: the velocity task's, kept.
    add("body_ang_vel", -0.05f, turning);
    const Vec3 L = m.angular_momentum;
    add("angular_momentum", -0.02f, L.x * L.x + L.y * L.y + L.z * L.z);
    {
      f32 out = 0;
      for (i32 j = 0; j < kActions; ++j) out += max_of(0.0f, soft_lower_[j] - p.joint[j]) + max_of(0.0f, p.joint[j] - soft_upper_[j]);
      add("dof_pos_limits", -1, out);
    }
    add("self_collisions", -1, static_cast<f32>(m.self_contacts));
    terminal = false;  // fell_over is dropped: an episode runs its 6 s
    return sum;
  }

 private:
  void resample_twist() {
    // UniformVelocityCommand._resample_command on the recipe's twist: tiny ranges, no standing envs,
    // and mjlab's base rel_forward_envs 0.2 (the recipe leaves it): those envs are told 0.3 m/s ahead.
    // No reward of this task reads the twist.
    note_varied("twist_command");
    twist_[0] = commands_.uniform(-0.01f, 0.01f);
    twist_[1] = commands_.uniform(-0.01f, 0.01f);
    twist_[2] = commands_.uniform(-0.05f, 0.05f);
    standing_ = commands_.uniform() <= 0.0f;  // rel_standing_envs 0
    if (commands_.uniform() <= 0.2f) {
      note_varied("forward_env");
      twist_[0] = max_of(std::fabs(twist_[0]), 0.3f);
      twist_[1] = twist_[2] = 0;
    }
    twist_left_ = commands_.uniform(6.0f, 12.0f);  // (EPISODE_LENGTH_S, 2 x EPISODE_LENGTH_S)
  }
  void resample_head() {
    note_varied("head_command");
    for (i32 i = 0; i < 4; ++i) head_[i] = commands_.uniform(-head_range_[i], head_range_[i]);
    head_left_ = commands_.uniform(2.0f, 5.0f);
  }
  void resample_body() {
    // UniformPoseCommand with zero_command_prob 0.3: three in ten are the plain stand.
    note_varied("body_command");
    for (i32 i = 0; i < 6; ++i) body_[i] = commands_.uniform(body_lo_[i], body_hi_[i]);
    if (commands_.uniform() < 0.3f) {
      note_varied("body_command_zero");
      for (f32& v : body_) v = 0;
    }
    body_left_ = commands_.uniform(2.0f, 5.0f);
  }

  i32 held_start_;
  bool plain_;
  game::DuckCollisions collisions_;
  bool gear_play_;
  Rng commands_;
  f32 twist_[3] = {}, head_[4] = {}, body_[6] = {};
  bool standing_ = false;
  f32 twist_left_ = 0, head_left_ = 0, body_left_ = 0;
  f32 mix_[4] = {};
  f32 head_range_[4] = {}, body_lo_[6] = {}, body_hi_[6] = {};
  f32 action_rate_weight_ = -0.1f, arrival_weight_ = 0, bias_weight_ = 0, torque_rate_weight_ = 0, body_weight_ = 0;
  f32 height_sharp_weight_ = 1, upright_sharp_weight_ = 1.5f, composite_weight_ = 3.75f;
  f32 home_[kActions] = {}, soft_lower_[kActions] = {}, soft_upper_[kActions] = {};
  game::GameWorld::WalkerMotion motion_;
  i32 air_[2] = {};
  f32 ema_[4] = {};
  f32 previous_vz_ = 0, previous_torque_[kActions] = {};
  bool have_vz_ = false, have_torque_ = false;
};

}  // namespace

std::unique_ptr<Task> make_standup_task(i32 start, bool plain, game::DuckCollisions collisions, bool gear_play) {
  return std::make_unique<StandupTask>(start, plain, collisions, gear_play);
}

}  // namespace kern::lehrer
