// Pollen's velstand recipe in Kern (env.h: make_velstand_task; docs/lehrer.md, "velstand"): the one
// network that walks, stands, falls protectively and gets up again - microduck_rl's
// make_microduck_velstand_env_cfg at b02fdea (flat ground) on mjlab 1.3.0. It is the velocity recipe
// (velocity_task.h) with every curriculum it inherits at its final stage (WARM_START: the network
// starts as the walking teacher), and on top:
//   * the robot robot_allcollisions.xml (game::DuckCollisions::all), with gear play (the recipe's
//     Backlash twin, what Pollen's published networks train on);
//   * body control while standing (StandingGatedPoseCommand, body_pose_tracking_locomotion,
//     variable_posture_body_relaxed, upright_body_cmd_relative);
//   * the yaw remap's turn-in-place bucket (20 %, |wz| from 0.2 rad/s) and track_yaw_fine;
//   * the recovery layer (upright_progress, height_progress, com_upward_velocity, fallen_tax,
//     recovery_success), the smoothness taxes cut to a tenth while fallen, air_time only upright,
//     head_pose_bias only upright;
//   * the servo protection (servo_impact, head_impact, trunk_impact on the floor's push,
//     servo_acc_spike, servo_stall, gentle_rise), from a quarter to full weight;
//   * the starts lying (face down, face up, on a side, in any orientation, with joints anywhere),
//     crouching, sitting (maybe_set_random_prone_orientation), the toppling shoves, fell_over off from
//     iteration 100 and fallen_too_long (8 s).
// What it learns from its two teachers besides PPO is the learner's (distill.h). Sources:
//   mjlab_microduck/tasks/microduck_velstand_env_cfg.py, mdp.py, distill.py (b02fdea)
//   mjlab/envs/mdp/events.py (push_by_setting_velocity), mjlab/sensor/contact_sensor.py
// The one thing that is not Pollen's: the ground. Pollen trains the series on rough terrain
// (Rough-Backlash); Kern has the flat floor (docs/lehrer.md, section 12).
#include "kern/lehrer/checkpoint.h"
#include "velocity_task.h"

namespace kern::lehrer {
namespace {

using detail::kLegs;
using detail::kStepsPerEnv;
using detail::square;
using detail::Stage;
using detail::staged;
using detail::WalkGates;

constexpr f32 kPi = 3.14159265f;
constexpr f32 kDeg = kPi / 180.0f;
// microduck_velstand_env_cfg.py's constants (b02fdea).
constexpr i32 kFellOverDisableIter = 100;      // FELL_OVER_DISABLE_ITER (warm start)
constexpr f32 kRewardGateTilt = 40.0f;         // REWARD_GATE_TILT_DEG
constexpr f32 kTermGateZ = 0.08f;              // TERM_GATE_Z
constexpr f32 kTermGateTilt = 40.0f;           // TERM_GATE_TILT_DEG
constexpr f32 kRecoveredTilt = 25.0f;          // RECOVERED_UP_TILT_DEG
constexpr f32 kRecoveredZ = 0.09f;             // RECOVERED_UP_Z
constexpr i32 kEconIter = 600;                 // RECOVERY_ECON_KICKIN_ITER (warm start)
constexpr i32 kProtectFullIter = kEconIter + 400;  // PROTECT_FULL_ITER
constexpr f32 kProtectStage0 = 0.25f;          // PROTECT_STAGE0_FRAC
constexpr f32 kFallenSmoothness = 0.1f;        // FALLEN_SMOOTHNESS_SCALE
constexpr f32 kFallenTimeout = 8.0f;           // FALLEN_TIMEOUT_S
constexpr f32 kBodyNominalZ = 0.116f;          // BODY_NOMINAL_Z
constexpr f32 kBodyMaxAngle = 12.0f * kDeg;    // BODY_CMD_MAX_ANGLE
constexpr f32 kBodyZLow = -0.025f, kBodyZHigh = 0.010f;  // BODY_CMD_Z_RANGE
constexpr f32 kBodyAliveXY = 0.002f, kBodyAliveYaw = 0.02f;  // BODY_ALIVE_XY, BODY_ALIVE_YAW
constexpr f32 kBodyZeroProb = 0.3f, kBodyZZeroProb = 0.5f;   // BODY_ZERO_CMD_PROB, BODY_Z_ZERO_PROB
constexpr i32 kBodyFullIter = 300;             // BODY_RANGE_STAGES_ITERS: half range, then full
// The prone ramp (PRONE_RAMP_STAGES, warm start: _PRONE_ITERS 150, 700, 1000, 1400): prone_prob,
// face_down_prob, crouch_prob; side_prob 0.5 throughout.
constexpr i32 kProneStep[5] = {0, 150, 700, 1000, 1400};
constexpr f32 kProne[5][3] = {{0.00f, 1.0f, 0.00f}, {0.00f, 1.0f, 0.20f}, {0.15f, 0.80f, 0.20f}, {0.30f, 0.65f, 0.20f}, {0.45f, 0.50f, 0.20f}};
constexpr f32 kSideProb = 0.5f;                // PRONE_SIDE_PROB
constexpr f32 kJointRandomProb = 0.5f, kJointRangeFrac = 0.9f, kJointRandomExtraZ = 0.06f;  // WIDE_*
constexpr f32 kSo3Prob = 0.25f, kSo3ExtraZ = 0.04f;
constexpr f32 kSitProb = 0.05f;
struct Override { i32 joint; f32 angle; };
constexpr Override kSitting[8] = {{1, 0.0f}, {2, -0.4079f}, {3, 1.35f}, {4, 0.0f}, {10, 0.0f}, {11, 0.4079f}, {12, -1.35f}, {13, 0.0f}};  // SIT_JOINT_OVERRIDES
// set_random_crouch_state's anchors (MJCF angles of the leg pitch chain).
constexpr Override kCrouch[6] = {{2, -1.15f}, {3, 1.25f}, {4, 1.05f}, {11, 1.15f}, {12, -1.25f}, {13, -1.05f}};
// TOPPLE_PUSH_STAGES: +- this m/s in x and y, every 4 to 8 s.
constexpr i32 kToppleStep[4] = {0, kFellOverDisableIter, 400, 800};
constexpr f32 kTopple[4] = {0.3f, 0.6f, 0.9f, 1.2f};

f32 smoothstep(f32 t) {
  t = clamp(t, 0.0f, 1.0f);
  return t * t * (3.0f - 2.0f * t);
}
// ZYX intrinsic Euler (yaw * pitch * roll) as Pollen's resets write it: (w, x, y, z).
void euler_quat(f32 roll, f32 pitch, f32 yaw, f32 q[4]) {
  const f32 cy = kern::dm::cos(yaw * 0.5f), sy = kern::dm::sin(yaw * 0.5f);
  const f32 cp = kern::dm::cos(pitch * 0.5f), sp = kern::dm::sin(pitch * 0.5f);
  const f32 cr = kern::dm::cos(roll * 0.5f), sr = kern::dm::sin(roll * 0.5f);
  q[0] = cr * cp * cy + sr * sp * sy;
  q[1] = sr * cp * cy - cr * sp * sy;
  q[2] = cr * sp * cy + sr * cp * sy;
  q[3] = cr * cp * sy - sr * sp * cy;
}

class VelstandTask final : public detail::VelocityTask {
 public:
  explicit VelstandTask(bool walk_only) : walk_only_(walk_only) {
    // the yaw remap's turn-in-place bucket (YAW_REMAP_TURN_IN_PLACE_FRACTION, _MIN_FRAC)
    turn_in_place_ = 0.2f;
    turn_min_frac_ = 0.2f;
    for (i32 j = 0; j < kActions; ++j) {
      const game::MicroDuckJoint r = game::micro_duck_joint(j);
      home_[j] = r.home;
      lower_[j] = r.lower;
      upper_[j] = r.upper;
    }
    progress(0);
  }

  std::string name() const override { return "velstand"; }
  bool gear_play() const override { return true; }  // the recipe's Backlash twin
  game::DuckCollisions collisions() const override { return game::DuckCollisions::all; }

  std::vector<std::string> reward_terms() const override {
    std::vector<std::string> t = VelocityTask::reward_terms();
    for (const char* n : {"track_yaw_fine", "body_pose_tracking", "upright_progress", "height_progress", "com_upward_velocity",
                          "joint_torque_rate_l2", "servo_impact", "head_impact", "trunk_impact", "servo_acc_spike", "servo_stall",
                          "gentle_rise", "fallen_tax", "recovery_success"})
      t.push_back(n);
    return t;
  }

  // The last stage of its own curricula (the prone ramp's) begins at 1400.
  i32 curriculum_end() const override { return 1400; }

  // (joint_torque_rate_l2's torques before: kept across a reset, as the recipe's)
  std::vector<u8> carried() const override {
    checkpoint::Writer w;
    w.vector(std::vector<f32>(torque_prev_, torque_prev_ + kActions));
    w.scalar(u8{have_torque_});
    return std::move(w.bytes);
  }
  bool carry(const u8* data, std::size_t size) override {
    checkpoint::Reader r{data, size};
    std::vector<f32> torque;
    u8 tq = 0;
    if (!r.vector(torque, kActions) || torque.size() != kActions || !r.scalar(tq) || !r.end()) return false;
    std::memcpy(torque_prev_, torque.data(), sizeof torque_prev_);
    have_torque_ = tq != 0;
    return true;
  }

  void progress(i32 iteration) override {
    const i64 counter = static_cast<i64>(iteration) * kStepsPerEnv + 1;
    const i32 k = kStepsPerEnv;
    // The velocity recipe's curricula, each at its final stage (_collapse_curricula_to_final).
    VelocityTask::progress(1 << 20);
    // fell_over: 70 degrees, then off (termination_param_curriculum, >=).
    fell_over_ = counter >= kFellOverDisableIter * k ? kPi : 70.0f * kDeg;
    // The prone ramp (event_param_curriculum, >=).
    i32 s = 0;
    for (i32 i = 0; i < 5; ++i) if (counter >= kProneStep[i] * k) s = i;
    prone_ = kProne[s][0];
    face_down_ = kProne[s][1];
    crouch_ = kProne[s][2];
    // The reward weights (reward_weight, >).
    const Stage econ_tax[] = {{0, 0.0f}, {kEconIter * k, -0.5f}};
    const Stage econ_bounty[] = {{0, 0.0f}, {kEconIter * k, 10.0f}};
    const Stage com_up[] = {{0, 0.0f}, {kEconIter * k, 2.0f}};
    const Stage protect[] = {{0, kProtectStage0}, {kProtectFullIter * k, 1.0f}};
    fallen_tax_weight_ = staged(econ_tax, counter);
    recovery_weight_ = staged(econ_bounty, counter);
    com_up_weight_ = staged(com_up, counter);
    protect_ = staged(protect, counter);
    // The toppling shoves (push_curriculum, >).
    topple_ = kTopple[0];
    for (i32 i = 0; i < 4; ++i) if (counter > kToppleStep[i] * k) topple_ = kTopple[i];
    // The body command's range (pose_command_range_curriculum, >=): half, then full.
    body_frac_ = counter >= kBodyFullIter * k ? 1.0f : 0.5f;
  }

  Start reset(Rng& rng) override {
    // The velocity recipe's reset (reset_base, the soles' friction), then random_prone_init over it.
    Start s = VelocityTask::reset(rng);
    events_ = Rng(rng.next());
    topple_left_ = events_.uniform(4.0f, 8.0f);
    world_ = nullptr;
    up_prev_ = height_prev_ = vz_prev_ = 0;
    std::memset(speed_prev_, 0, sizeof speed_prev_);
    tax_armed_ = recovery_armed_ = false;
    fallen_s_ = fallen_timer_ = 0;
    if (held_ || !randomize || walk_only_) return s;  // (a comparison run or an evaluation: the velocity recipe's start)
    // maybe_set_random_prone_orientation: one draw splits the resets into prone, crouch, sit, upright.
    const f32 u = rng.uniform();
    if (u < prone_) {
      s.posed = true;
      const f32 yaw = rng.uniform(-kPi, kPi), cy = kern::dm::cos(yaw * 0.5f), sy = kern::dm::sin(yaw * 0.5f), h = 0.70710678f;
      const f32 sign = rng.uniform() < 0.5f ? 1.0f : -1.0f;
      const bool side = rng.uniform() < kSideProb, down = rng.uniform() < face_down_;
      f32 q[4];
      if (side) {
        note_varied("start_side");
        const f32 v[4] = {h * cy, sign * h * cy, sign * h * sy, h * sy};
        std::memcpy(q, v, sizeof q);
      } else if (down) {
        note_varied("start_face_down");
        const f32 v[4] = {h * cy, -h * sy, h * cy, h * sy};
        std::memcpy(q, v, sizeof q);
      } else {
        note_varied("start_face_up");
        const f32 v[4] = {h * cy, h * sy, -h * cy, h * sy};
        std::memcpy(q, v, sizeof q);
      }
      f32 z = rng.uniform(0.05f, 0.09f);  // prone_z_min, prone_z_max
      const bool so3 = rng.uniform() < kSo3Prob;
      if (so3) {
        // _uniform_random_quat (Shoemake)
        note_varied("start_any_orientation");
        const f32 a = rng.uniform(), b = rng.uniform(), c = rng.uniform();
        const f32 ra = std::sqrt(1 - a), rb = std::sqrt(a);
        q[0] = ra * kern::dm::sin(2 * kPi * b);
        q[1] = ra * kern::dm::cos(2 * kPi * b);
        q[2] = rb * kern::dm::sin(2 * kPi * c);
        q[3] = rb * kern::dm::cos(2 * kPi * c);
        z += kSo3ExtraZ;
      }
      if (rng.uniform() < kJointRandomProb || so3) {
        // randomize_servo_joints_uniform: each servo joint over the central 0.9 of its range
        note_varied("start_joints_random");
        for (i32 j = 0; j < kActions; ++j) {
          const f32 mid = 0.5f * (lower_[j] + upper_[j]), half = 0.5f * (upper_[j] - lower_[j]) * kJointRangeFrac;
          s.joints[j] = mid + rng.uniform(-1.0f, 1.0f) * half - home_[j];
        }
        z += kJointRandomExtraZ;
      }
      s.rotation = Quat{q[1], q[2], q[3], q[0]};
      s.dz = z - game::micro_duck_standing_height();
    } else if (u < prone_ + crouch_) {
      // set_random_crouch_state: depth lambda between standing and the deep-crouch anchor
      note_varied("start_crouch");
      s.posed = true;
      const f32 lam = rng.uniform(0.35f, 1.0f);
      std::memset(s.joints, 0, sizeof s.joints);
      for (const Override& o : kCrouch) s.joints[o.joint] = lam * (o.angle - home_[o.joint]);
      for (i32 j = 0; j < kActions; ++j) s.joints[j] += rng.uniform(-1.0f, 1.0f) * 0.12f;
      const f32 pitch = max_of(lam * 55.0f * kDeg + rng.uniform(-1.0f, 1.0f) * 10.0f * kDeg, 5.0f * kDeg);
      const f32 roll = rng.uniform(-1.0f, 1.0f) * 8.0f * kDeg, yaw = rng.uniform(-kPi, kPi);
      f32 q[4];
      euler_quat(roll, pitch, yaw, q);
      s.rotation = Quat{q[1], q[2], q[3], q[0]};
      s.dz = 0.115f + lam * (0.06f - 0.115f) + rng.uniform(0.0f, 0.01f) - game::micro_duck_standing_height();
    } else if (u < prone_ + crouch_ + kSitProb) {
      // set_random_ground_state's sitting bucket with the recipe's sit_params
      note_varied("start_sitting");
      s.posed = true;
      const f32 yaw = rng.uniform(-kPi, kPi), pitch = rng.uniform(-1.0f, 1.0f) * 20.0f * kDeg, roll = rng.uniform(-1.0f, 1.0f) * 20.0f * kDeg;
      f32 q[4];
      euler_quat(roll, pitch, yaw, q);
      s.rotation = Quat{q[1], q[2], q[3], q[0]};
      s.dz = rng.uniform(0.06f, 0.09f) - game::micro_duck_standing_height();
      std::memset(s.joints, 0, sizeof s.joints);
      for (const Override& o : kSitting) s.joints[o.joint] = o.angle - home_[o.joint];
      for (i32 j = 0; j < kActions; ++j) s.joints[j] += 0.15f * rng.normal();
    } else {
      note_varied("start_standing");
    }
    return s;
  }

  void started(game::GameWorld& world, game::ActorId duck) override {
    VelocityTask::started(world, duck);
    world_ = &world;
    duck_ = duck;
  }

  bool interval_events(game::GameWorld& world, game::ActorId duck) override {
    // topple_push: push_by_setting_velocity, +- the curriculum's range in x and y, every 4 to 8 s.
    if (!randomize || held_ || walk_only_ || (topple_left_ -= kControlDt) > 0) return false;
    note_varied("topple_push");
    world.walker_push(duck, {events_.uniform(-topple_, topple_), events_.uniform(-topple_, topple_), 0});
    topple_left_ = events_.uniform(4.0f, 8.0f);
    return true;
  }

  f32 reward(const Tick& t, bool& terminal) override {
    begin_terms();
    const auto& p = t.probe;
    const game::GameWorld::WalkerMotion& m = motion_;
    const bool fresh = t.length <= 1;  // episode_length_buf <= 1
    // What the gates read of the trunk: its height, cos(tilt) = 1 - 2 (qx^2 + qy^2), its tilt.
    const f32 z = p.position.z;
    const f32 cos_tilt = 1.0f - 2.0f * (p.rotation.x * p.rotation.x + p.rotation.y * p.rotation.y);
    const f32 tilt_deg = kern::dm::acos(clamp(cos_tilt, -1.0f, 1.0f)) / kDeg;
    const bool fallen = cos_tilt < kern::dm::cos(kRewardGateTilt * kDeg);  // _fallen_mask(0, 40 deg)
    const f32 vz = p.rotation.rotate(m.root_velocity).z;

    // The velocity recipe's terms with velstand's changes.
    WalkGates g;
    g.action_rate_scale = fallen ? kFallenSmoothness : 1.0f;
    g.air_time_scale = fallen ? 0.0f : 1.0f;
    g.head_bias_gate = smoothstep((z - 0.09f) / (0.11f - 0.09f)) * smoothstep((kRewardGateTilt - tilt_deg) / (kRewardGateTilt - 20.0f));
    {
      // variable_posture_body_relaxed: standing (below walking_threshold) with z, roll or pitch commanded
      const f32 total = std::sqrt(twist_[0] * twist_[0] + twist_[1] * twist_[1]) + std::fabs(twist_[2]);
      g.body_relaxed = total < 0.01f && (body_[2] != 0 || body_[3] != 0 || body_[4] != 0);
      // upright_body_cmd_relative: gravity against the commanded roll and pitch
      g.upright_target[0] = kern::dm::sin(body_[4]);
      g.upright_target[1] = -kern::dm::sin(body_[3]) * kern::dm::cos(body_[4]);
    }
    walk_terms(t, g);

    // track_yaw_fine (std 0.35, weight 2): the yaw rate alone.
    add("track_yaw_fine", 2, kern::dm::exp(-square(twist_[2] - m.root_spin.z) / square(0.35f)));
    // body_pose_tracking_locomotion (weight 2; z std 1 cm about 0.116 m, roll and pitch 5 degrees; x, y,
    // yaw weigh 0), only while the twist is a standing env.
    {
      const Quat r = p.rotation;
      const f32 roll = kern::dm::atan2(2.0f * (r.w * r.x + r.y * r.z), 1.0f - 2.0f * (r.x * r.x + r.y * r.y));
      const f32 pitch = kern::dm::asin(clamp(2.0f * (r.w * r.y - r.z * r.x), -1.0f, 1.0f));
      const f32 rz = kern::dm::exp(-square((z - (kBodyNominalZ + body_[2])) / 0.01f));
      const f32 rr = kern::dm::exp(-square((roll - body_[3]) / (5 * kDeg)));
      const f32 rp = kern::dm::exp(-square((pitch - body_[4]) / (5 * kDeg)));
      add("body_pose_tracking", 2, (rz + rr + rp) / 3.0f * (standing_ ? 1.0f : 0.0f));
    }
    // upright_progress (5) and height_progress (30, ceiling 0.115 m): potentials, the change per step.
    {
      const f32 up = cos_tilt, height = min_of(z, 0.115f);
      if (fresh) up_prev_ = up, height_prev_ = height;
      add("upright_progress", 5, up - up_prev_);
      add("height_progress", 30, height - height_prev_);
      up_prev_ = up;
      height_prev_ = height;
    }
    // com_upward_velocity (0, then 2 from iteration 600): rising, below 0.125 m, while fallen.
    add("com_upward_velocity", com_up_weight_, max_of(vz, 0.0f) * (z < 0.125f ? 1.0f : 0.0f) * (fallen ? 1.0f : 0.0f));
    // joint_torque_rate_l2_fallen_scaled (-2e-3): the change of each servo's torque over the step.
    {
      f32 rate = 0;
      if (have_torque_)
        for (i32 j = 0; j < kActions; ++j) rate += square(p.servo_motor[j] - torque_prev_[j]);
      std::memcpy(torque_prev_, p.servo_motor, sizeof torque_prev_);
      have_torque_ = true;
      add("joint_torque_rate_l2", -2e-3f, rate * (fallen ? kFallenSmoothness : 1.0f));
    }
    // The servo protection, from a quarter to full weight at iteration 1000: the floor's push beyond a
    // threshold on the housings (2 N), the head (15 N), the trunk (20 N); joint accelerations beyond
    // 300 rad/s^2; servos pushing hard (|torque| > 0.4 N m) against what does not move (< 0.5 rad/s);
    // the trunk's vertical acceleration (gentle_rise, positive weight on -|a_z|).
    {
      game::GameWorld::WalkerGroundForces f;
      if (!world_ || !world_->walker_ground_forces(duck_, f)) f = {};
      auto above = [](Vec3 force, f32 threshold) { return max_of(length(force) - threshold, 0.0f); };
      add("servo_impact", -0.02f * protect_, above(f.housings, 2.0f));
      add("head_impact", -0.01f * protect_, above(f.head, 15.0f));
      add("trunk_impact", -0.01f * protect_, above(f.trunk, 20.0f));
      f32 spike = 0, stalled = 0;
      for (i32 j = 0; j < kActions; ++j) {
        const f32 acc = fresh ? 0.0f : (p.joint_speed[j] - speed_prev_[j]) / kControlDt;
        spike += max_of(std::fabs(acc) - 300.0f, 0.0f);
        stalled += std::fabs(p.servo_motor[j]) > 0.4f && std::fabs(p.joint_speed[j]) < 0.5f ? 1.0f : 0.0f;
      }
      std::memcpy(speed_prev_, p.joint_speed, sizeof speed_prev_);
      add("servo_acc_spike", -1e-3f * protect_, spike);
      add("servo_stall", -0.05f * protect_, stalled);
      const f32 a = fresh ? 0.0f : (vz - vz_prev_) / kControlDt;
      vz_prev_ = vz;
      add("gentle_rise", 0.005f * protect_, -std::fabs(a));
    }
    // fallen_tax (0, then -0.5 from iteration 600): armed by a fall, released only when up again
    // (tilt under 25 degrees and higher than 0.09 m).
    const bool up = cos_tilt > kern::dm::cos(kRecoveredTilt * kDeg) && z > kRecoveredZ;
    {
      if (fresh) tax_armed_ = false;
      tax_armed_ = (tax_armed_ || fallen) && !up;
      add("fallen_tax", fallen_tax_weight_, tax_armed_ ? 1.0f : 0.0f);
    }
    // recovery_success (0, then 10 from iteration 600): once, when a duck fallen for 0.5 s is up.
    {
      if (fresh) fallen_s_ = 0, recovery_armed_ = false;
      fallen_s_ = fallen ? fallen_s_ + kControlDt : 0.0f;
      recovery_armed_ = recovery_armed_ || fallen_s_ >= 0.5f;
      const bool fired = recovery_armed_ && up;
      if (fired) recovery_armed_ = false;
      add("recovery_success", recovery_weight_, fired ? 1.0f : 0.0f);
    }
    // The end: fell_over (until iteration 100: tilted beyond 70 degrees), fallen_too_long (low or
    // tilted beyond 40 degrees for 8 s on end).
    {
      if (fresh) fallen_timer_ = 0;
      const bool down = z < kTermGateZ || cos_tilt < kern::dm::cos(kTermGateTilt * kDeg);
      fallen_timer_ = down ? fallen_timer_ + kControlDt : 0.0f;
    }
    terminal = p.gravity.z > -kern::dm::cos(fell_over_) || fallen_timer_ >= kFallenTimeout;
    return sum_;
  }

 private:
  void resample_body() override {
    // StandingGatedPoseCommand: drawn as UniformPoseCommand (zero_command_prob 0.3), then z zeroed
    // with probability 0.5 (axis_zero_prob); what the duck is told is this x is_standing_env.
    note_varied("body_command");
    const f32 a = kBodyMaxAngle * body_frac_;
    const f32 lo[6] = {-kBodyAliveXY, -kBodyAliveXY, kBodyZLow * body_frac_, -a, -a, -kBodyAliveYaw};
    const f32 hi[6] = {kBodyAliveXY, kBodyAliveXY, kBodyZHigh * body_frac_, a, a, kBodyAliveYaw};
    for (i32 i = 0; i < 6; ++i) body_raw_[i] = commands_.uniform(lo[i], hi[i]);
    if (commands_.uniform() < kBodyZeroProb) {
      note_varied("body_command_zero");
      for (f32& v : body_raw_) v = 0;
    }
    if (commands_.uniform() < kBodyZZeroProb) {
      note_varied("body_command_axis_zero");
      body_raw_[2] = 0;
    }
    body_left_ = commands_.uniform(2.0f, 5.0f);
  }
  void update_body() override {
    for (i32 i = 0; i < 6; ++i) body_[i] = standing_ ? body_raw_[i] : 0.0f;
  }

  bool walk_only_;
  f32 home_[kActions] = {}, lower_[kActions] = {}, upper_[kActions] = {};
  f32 fell_over_ = 70.0f * kDeg, prone_ = 0, face_down_ = 1, crouch_ = 0, topple_ = 0.3f, body_frac_ = 0.5f;
  f32 fallen_tax_weight_ = 0, recovery_weight_ = 0, com_up_weight_ = 0, protect_ = kProtectStage0;
  f32 body_raw_[6] = {};
  Rng events_;
  f32 topple_left_ = 0;
  game::GameWorld* world_ = nullptr;
  game::ActorId duck_ = 0;
  f32 up_prev_ = 0, height_prev_ = 0, vz_prev_ = 0;
  f32 torque_prev_[kActions] = {}, speed_prev_[kActions] = {};
  bool have_torque_ = false, tax_armed_ = false, recovery_armed_ = false;
  f32 fallen_s_ = 0, fallen_timer_ = 0;
};

}  // namespace

std::unique_ptr<Task> make_velstand_task(bool walk_only) { return std::make_unique<VelstandTask>(walk_only); }

}  // namespace kern::lehrer
