// The Lehrer's environment: one Micro Duck in its own headless GameWorld (see env.h).
#include "kern/lehrer/env.h"
#include "kern/lehrer/checkpoint.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "box3d/constants.h"
#include "kern/core/dmath.h"
#include "kern/game/servo.h"
#include "kern/game/walker.h"
#include "kern/gfx/renderer.h"

namespace kern::lehrer {

Ledger*& ledger() {
#if defined(__wasi__)  // (one thread)
  static Ledger* open = nullptr;
#else
  thread_local Ledger* open = nullptr;
#endif
  return open;
}

const std::vector<const char*>& varied_quantities() {
  static const std::vector<const char*> names = {
      // the start (Task::reset) and a task's own scene
      "start_yaw", "start_roll", "start_pitch", "start_height", "start_pose", "sole_friction", "scene",
      // the build (game::vary_micro_duck; what a robot built with another servo weighs)
      "trunk_mass", "trunk_com", "head_com", "robot_mass", "robot_head", "robot_head_place",
      // each servo, the gears, the battery, the bus (ServoProfile's spreads and ranges)
      "servo_stiffness", "servo_damping", "servo_friction", "servo_torque", "servo_armature",
      "gear_friction", "battery_voltage", "battery_sag", "bus_delay",
      // the sensors (Task::Noise)
      "encoder_bias", "imu_mount", "imu_lag", "sensor_delay", "gyro_noise", "gravity_noise", "joint_pos_noise", "joint_vel_noise",
      // the shoves
      "push", "push_interval",
      // an episode on the clean robot (Recipe::clean_share)
      "clean_episode",
      // the velocity recipe's commands (velocity.cpp): the twist, its standing, forward-only and
      // turn-in-place envs, the head's and the body's pose
      "twist_command", "standing_env", "forward_env", "turn_in_place_env", "head_command", "body_command",
      // the stand-up recipe's starts (standup.cpp: lying on its front, on its back, sitting, standing)
      // and its plain-stand body commands
      "start_face_down", "start_face_up", "start_sitting", "start_standing", "body_command_zero",
      // the velstand recipe's (velstand.cpp): lying on a side, in any orientation, crouching, with its
      // joints anywhere; a body command's axis zeroed; the toppling shoves
      "start_side", "start_any_orientation", "start_crouch", "start_joints_random", "body_command_axis_zero", "topple_push"};
  return names;
}

struct DuckEnv::Impl {
  Renderer renderer;
  std::unique_ptr<game::GameWorld> world;
  // The level of an episode: the clean robot (the Studio's duck, Pollen's scene for trying policies),
  // and the robot as Pollen trains on it, with gear play at every servo (Task::randomize).
  game::Level base, base_play;
  Impl() {
    renderer.set_headless();
    world = std::make_unique<game::GameWorld>(renderer);
  }
  ~Impl() { world.reset(); }
};

i32 world_capacity() { return B3_MAX_WORLDS; }

DuckEnv::DuckEnv(std::unique_ptr<Task> task, u64 seed, i32 substeps) : impl_(std::make_unique<Impl>()), task_(std::move(task)), rng_(seed), robot_seed_(Rng(seed ^ 0xD1B54A32D192ED03ull).next()) {
  for (int play = 0; play < 2; ++play) {
    game::Level& l = play ? impl_->base_play : impl_->base;
    l.name = "Training";
    l.world.step_hz = game::kWalkerStepHz;
    l.world.ground = true;
    l.world.ground_friction = 1.0f;  // as the example level's floor
    duck_ = game::add_micro_duck(l, {0, 0, 0}, false, play == 1, task_->collisions());
    if (substeps > 0) l.world.substeps = substeps;
    l.find(duck_)->controller->autonomous = false;
    l.world.player = 0;
  }
  max_steps_ = max_of(1, static_cast<i32>(std::lround(task_->episode_seconds() / kControlDt)));
  obs_.assign(kObs, 0.0f);
  critic_.assign(static_cast<std::size_t>(critic_size()), 0.0f);
}

DuckEnv::~DuckEnv() = default;

void DuckEnv::use_cpu_mujoco_contacts() {
  game::use_cpu_mujoco_contacts(impl_->base);
  game::use_cpu_mujoco_contacts(impl_->base_play);
}

game::GameWorld& DuckEnv::world() { return *impl_->world; }

i32 DuckEnv::push_interval() {
  const Task::Noise& n = task_->noise;
  if (n.push_every_max > n.push_every_min) note_varied("push_interval");
  return static_cast<i32>(std::lround(rng_.uniform(n.push_every_min, n.push_every_max) / kControlDt));
}

void DuckEnv::reset() {
  if (checkpoint_enabled_) {
    reset_rng_ = rng_.state;
    reset_progress_ = training_progress_;
    reset_push_scale_ = push_scale;
    reset_carry_ = task_->carried();
    replay_progress_.clear(); replay_push_.clear(); replay_actions_.clear();
  }
  // (one draw per episode, and only for a training with clean episodes: a run without them draws as before)
  if (clean_share > 0) {
    if (varied_ < 0) varied_ = task_->randomize ? 1 : 0;
    task_->randomize = varied_ == 1 && !(rng_.uniform() < clean_share);
    if (varied_ == 1 && !task_->randomize) note_varied("clean_episode");
  }
  const Task::Start s = task_->reset(rng_);
  game::Level l = task_->randomize && task_->gear_play() ? impl_->base_play : impl_->base;
  const std::size_t actors = l.actors.size();
  task_->scene(l, rng_);  // fresh deterministic obstacles / objects for each episode
  if (ledger()) {
    // (the start is the task's to draw: what it gave other than the plain start)
    if (s.yaw != 0) note_varied("start_yaw");
    if (s.roll != 0) note_varied("start_roll");
    if (s.pitch != 0) note_varied("start_pitch");
    if (s.dz != 0) note_varied("start_height");
    if (l.actors.size() != actors) note_varied("scene");
    for (const std::string& t : task_->reward_terms()) ledger()->declared.insert(ledger()->task + "/" + t);
  }
  game::Actor* trunk = l.find(duck_);
  trunk->transform.rotation = {s.roll, s.pitch, s.yaw};
  if (s.posed) {
    note_varied("start_pose");
    trunk->transform.rotation = game::quat_to_euler(s.rotation);
    game::pose_micro_duck(l, duck_, s.joints);
  }
  trunk->transform.position.z += s.dz * game::kWalkerScale;
  const Task::Noise& n = task_->noise;
  // The robot itself: from a stream of its own, begun anew at every reset - the same draws every episode - or, for a
  // task that has a new robot each time, from this episode's. (A resumed training has the same: it is this duck's seed.)
  Rng robot(task_->one_robot() ? robot_seed_ : rng_.next());
  if (task_->randomize) {
    const f32 sole = robot.uniform(n.sole_min, n.sole_max);
    if (n.sole_max > n.sole_min) note_varied("sole_friction");
    for (game::Actor& a : l.actors)
      for (game::ColliderComponent& c : a.colliders)
        if (c.impact_sound == "builtin:plastic_step") c.friction *= sole;
    // What this robot weighs, built with its servos: weighed, or drawn from what it may weigh
    // (ServoProfile::robot_mass). The trunk's share first: the variation below scales the built trunk.
    f32 robot_mass = servo.robot_mass;
    if (robot_mass <= 0 && servo.robot_mass_max > servo.robot_mass_min) {
      note_varied("robot_mass");
      robot_mass = rng_.uniform(servo.robot_mass_min, servo.robot_mass_max);
    }
    // ... and its head, until that is measured (robot_head_spread, robot_head_place).
    f32 robot_head = servo.robot_head, head_forward = servo.robot_head_forward, head_up = servo.robot_head_up;
    if (robot_head > 0 && servo.robot_head_spread > 0) {
      note_varied("robot_head");
      robot_head += rng_.uniform(-servo.robot_head_spread, servo.robot_head_spread);
    }
    if (servo.robot_head_place > 0) {
      note_varied("robot_head_place");
      head_forward += rng_.uniform(-servo.robot_head_place, servo.robot_head_place);
      head_up += rng_.uniform(-servo.robot_head_place, servo.robot_head_place);
    }
    const auto as_drawn = [&](game::ServoProfile p) {
      p.robot_mass = robot_mass;
      p.robot_head = robot_head;
      p.robot_head_forward = head_forward;
      p.robot_head_up = head_up;
      return p;
    };
    game::set_micro_duck_servo(l, duck_, 0, as_drawn(servo));
    game::DuckVariation v;
    if (n.mass_max > n.mass_min) note_varied("trunk_mass");
    if (n.com > 0) note_varied("trunk_com");
    if (n.head_com > 0) note_varied("head_com");
    // (mjlab's pseudo_inertia: e^(2 alpha) on mass and inertia, alpha uniform - even in the factor's logarithm)
    v.trunk_mass = kern::dm::exp(robot.uniform(kern::dm::log(n.mass_min), kern::dm::log(n.mass_max)));
    v.trunk_com = {rng_.uniform(-n.com, n.com), rng_.uniform(-n.com, n.com), rng_.uniform(-n.com, n.com)};
    for (Vec3& c : v.head_com) c = {rng_.uniform(-n.head_com, n.head_com), rng_.uniform(-n.head_com, n.head_com), rng_.uniform(-n.head_com, n.head_com)};
    game::vary_micro_duck(l, duck_, v);
    // Each servo its own (they differ from unit to unit), the bus one delay.
    auto spread = [&](f32 value, f32 rel, const char* name) {
      if (rel <= 0) return value;
      note_varied(name);
      return value * rng_.uniform(1 - rel, 1 + rel);
    };
    // This robot's gears and battery (Pollen's training: one friction factor, one voltage and one
    // sag per robot - FrictionDRBamActuator, vin_range, vin_drop_gain_range).
    if (servo.friction_scale_max > servo.friction_scale_min) note_varied("gear_friction");
    const f32 friction_scale = servo.friction_scale_max > servo.friction_scale_min ? rng_.uniform(servo.friction_scale_min, servo.friction_scale_max)
                                                                                   : spread(servo.friction_scale, servo.spread_friction, "gear_friction");
    if (servo.voltage_max > servo.voltage_min) note_varied("battery_voltage");
    if (servo.voltage_drop_max > servo.voltage_drop_min) note_varied("battery_sag");
    const f32 voltage = servo.voltage_max > servo.voltage_min ? robot.uniform(servo.voltage_min, servo.voltage_max) : servo.voltage;
    const f32 voltage_drop = servo.voltage_drop_max > servo.voltage_drop_min ? robot.uniform(servo.voltage_drop_min, servo.voltage_drop_max) : servo.voltage_drop;
    for (i32 link = 1; link <= kActions + 1; ++link) {
      game::ServoProfile p = servo;
      p.stiffness = spread(servo.stiffness, servo.spread_stiffness, "servo_stiffness");
      p.damping = spread(servo.damping, servo.spread_damping, "servo_damping");
      p.friction = spread(servo.friction, servo.spread_friction, "servo_friction");
      p.torque = spread(servo.torque, servo.spread_torque, "servo_torque");
      p.armature = spread(servo.armature, servo.spread_armature, "servo_armature");
      p.friction_scale = friction_scale;
      p.voltage = voltage;
      p.voltage_drop = voltage_drop;
      game::set_micro_duck_servo(l, duck_, link, as_drawn(p));
    }
    // The bus delay: a lag in whole physics steps, drawn anew in every step from the profile's range
    // (DuckEnv::step) - Pollen's training (mjlab's actuator delay, delay_min_lag .. delay_max_lag with
    // its update period 0). The duck's history of commands is as long as the longest lag.
    lag_min_ = lag_max_ = -1;
    if (servo.delay_max > servo.delay_min) {
      note_varied("bus_delay");
      const f32 hz = game::kWalkerSlow * l.world.step_hz;  // physics steps per real second
      lag_min_ = max_of(0, static_cast<i32>(std::lround(servo.delay_min * hz)));
      lag_max_ = max_of(lag_min_, static_cast<i32>(std::lround(servo.delay_max * hz)));
    }
    l.find(duck_)->controller->servo_delay = lag_max_ >= 0 ? servo.delay_max : servo.delay;
  } else {
    lag_min_ = lag_max_ = -1;
    game::set_micro_duck_servos(l, duck_, servo);
  }
  game::GameWorld& w = *impl_->world;
  if (!w.start(l, game::SimMode::simulate)) {
    // A duck without a world would train on nothing (its probe reads nothing, every episode ends at
    // once): a training never goes on like that.
    std::fprintf(stderr, "kern_lehrer: a duck's world did not start: %s\n", kern::last_error());
    std::abort();
  }
  w.set_walker_external(duck_, true);
  task_->started(w, duck_);
  step_ = 0;
  length_start_ = 0;
  staggered_ = false;
  return_ = 0;
  std::memset(previous_action_, 0, sizeof previous_action_);
  std::memset(last_action_, 0, sizeof last_action_);
  for (i32 g = 0; g < 2; ++g) {
    imu_lag_[g] = 0;
    imu_phase_[g] = static_cast<i32>(rng_.next() % static_cast<u64>(max_of(1, n.imu_lag_period)));
  }
  sensor_lag_ = 0;
  if (const i32 most = static_cast<i32>(std::lround(servo.sensor_delay_max / kControlDt)); task_->randomize && most > 0) {
    note_varied("sensor_delay");
    sensor_lag_ = static_cast<i32>(rng_.next() % static_cast<u64>(most + 1));
  }
  if (task_->randomize && n.encoder_bias > 0) note_varied("encoder_bias");
  for (f32& b : bias_) b = task_->randomize ? robot.uniform(-n.encoder_bias, n.encoder_bias) : 0.0f;
  // Both halves of a zero that is off, as in Pollen's training (mjlab 1.3.0): the joint reads it (observe: joint_pos +
  // encoder_bias), and it goes to what it is told less that (actions.py JointPositionAction: target - encoder_bias).
  w.set_walker_encoder_bias(duck_, bias_);
  // The IMU's mounting error: a turn about a random axis (uniform on the sphere) by up to imu_mount degrees.
  imu_mount_ = Quat{};
  if (task_->randomize && n.imu_mount > 0) {
    note_varied("imu_mount");
    const f32 z = robot.uniform(-1.0f, 1.0f), phi = robot.uniform(0.0f, 6.28318531f), r = std::sqrt(max_of(0.0f, 1 - z * z));
    const f32 half = 0.5f * robot.uniform(0.0f, n.imu_mount) * 0.0174532925f;
    const f32 sn = kern::dm::sin(half);
    imu_mount_ = Quat{r * kern::dm::cos(phi) * sn, r * kern::dm::sin(phi) * sn, z * sn, kern::dm::cos(half)};
  }
  next_push_ = push_interval();
  w.walker_probe(duck_, probe_);
  observe();
}

void DuckEnv::observe() {
  game::GameWorld& w = *impl_->world;
  w.walker_observation(duck_, obs_.data());
  task_->command(obs_.data(), step_);
  task_->augment_observation(obs_.data(), probe_);
  // The critic sees the clean state, now; the actor what the robot's sensors give (noise, bias, lateness - the joints'
  // speeds one tick old: walker_observation; Pollen's recipes delay the actor's term alone).
  std::memcpy(critic_.data(), obs_.data(), sizeof(f32) * kObs);
  for (i32 j = 0; j < kActions; ++j) critic_[static_cast<std::size_t>(20 + j)] = probe_.joint_speed[j];
  if (task_->privileged()) task_->privileged(probe_, critic_.data() + kObs);
  task_->before_action(critic_.data(), probe_, step_);
  if (task_->randomize) {
    const Task::Noise& n = task_->noise;
    // The IMU reads the trunk's turning and gravity in its own, slightly turned frame.
    const Quat to_imu{-imu_mount_.x, -imu_mount_.y, -imu_mount_.z, imu_mount_.w};
    const Vec3 gyro = to_imu.rotate({obs_[0], obs_[1], obs_[2]}), gravity = to_imu.rotate({obs_[3], obs_[4], obs_[5]});
    obs_[0] = gyro.x; obs_[1] = gyro.y; obs_[2] = gyro.z;
    obs_[3] = gravity.x; obs_[4] = gravity.y; obs_[5] = gravity.z;
    for (i32 i = 0; i < 3; ++i) obs_[static_cast<std::size_t>(i)] += rng_.uniform(-n.gyro, n.gyro);
    for (i32 i = 3; i < 6; ++i) obs_[static_cast<std::size_t>(i)] += rng_.uniform(-n.gravity, n.gravity);
    // What was read, as late as it comes: this tick's reading or an earlier one, with the noise it was read with.
    f32 now[6];
    std::memcpy(now, obs_.data(), sizeof now);
    // (the readings of the last imu_lag ticks, each at its tick's place: as late as drawn, or as far back as there are)
    const std::size_t kept = static_cast<std::size_t>(max_of(1, n.imu_lag));
    if (imu_.size() != kept) imu_.assign(kept, {});
    for (std::size_t g = 0; g < 2; ++g) {
      if (n.imu_lag > 0 && (step_ + imu_phase_[g]) % max_of(1, n.imu_lag_period) == 0) {
        note_varied("imu_lag");
        imu_lag_[g] = static_cast<i32>(rng_.next() % static_cast<u64>(n.imu_lag + 1));
      }
      if (const i32 late = min_of(imu_lag_[g], step_); late > 0)
        std::memcpy(obs_.data() + 3 * g, imu_[static_cast<std::size_t>(step_ - late) % kept].data() + 3 * g, 3 * sizeof(f32));
    }
    std::memcpy(imu_[static_cast<std::size_t>(step_) % kept].data(), now, sizeof now);
    if (ledger()) {
      if (n.gyro > 0) note_varied("gyro_noise");
      if (n.gravity > 0) note_varied("gravity_noise");
      if (n.joint_pos > 0) note_varied("joint_pos_noise");
      if (n.joint_vel > 0) note_varied("joint_vel_noise");
    }
    for (i32 j = 0; j < kActions; ++j) {
      obs_[static_cast<std::size_t>(6 + j)] += bias_[j] + rng_.uniform(-n.joint_pos, n.joint_pos);
      obs_[static_cast<std::size_t>(20 + j)] += rng_.uniform(-n.joint_vel, n.joint_vel);
    }
  }
  // The built robot's own IMU chain (game::median_of_three: the gyro, as kern_robotd feeds it): on the clean robot too - it
  // belongs to the robot, not to the randomisation. In training it filters the noisy readings, as the robot's decoder does.
  if (servo.sensor_filter > 0) game::median_of_three(obs_.data(), imu_before_, step_ > 0);
  if (task_->randomize) {
    if (sensor_lag_ > 0) {
      const std::size_t held = static_cast<std::size_t>(sensor_lag_) + 1;
      if (sensed_.size() != held) sensed_.assign(held, {});
      std::memcpy(sensed_[static_cast<std::size_t>(step_) % held].data(), obs_.data(), sizeof(f32) * kSensed);
      std::memcpy(obs_.data(), sensed_[static_cast<std::size_t>(step_ - min_of(sensor_lag_, step_)) % held].data(), sizeof(f32) * kSensed);
    }
  }
}

Env::Step DuckEnv::step(const f32* action) {
  game::GameWorld& w = *impl_->world;
  std::memcpy(previous_action_, last_action_, sizeof previous_action_);
  for (i32 j = 0; j < kActions; ++j) last_action_[j] = std::isfinite(action[j]) ? action[j] : 0.0f;
  if (checkpoint_enabled_) {
    replay_progress_.push_back(training_progress_);
    replay_push_.push_back(push_scale);
    replay_actions_.insert(replay_actions_.end(),last_action_,last_action_+kActions);
  }
  w.set_walker_action(duck_, last_action_);
  // One control tick: the fixed steps until the next one is due (4 at the walker rate).
  i32 guard = 0;
  do {
    if (lag_max_ >= 0)  // (uniform over lag_min_ .. lag_max_, both ends included)
      w.set_walker_lag(duck_, lag_min_ + min_of(static_cast<i32>(rng_.uniform() * static_cast<f32>(lag_max_ - lag_min_ + 1)), lag_max_ - lag_min_));
    w.step_once();
    task_->physics_step(w, duck_);
  } while (!w.walker_tick_due(duck_) && ++guard < 64);
  ++step_;
  w.walker_probe(duck_, probe_);
  Step r;
  r.reward = task_->reward(Tick{probe_, last_action_, previous_action_, step_}, r.terminal);
  if (Ledger* led = ledger()) {
    for (const auto& term : task_->terms) {
      const std::string key = led->task + "/" + term.first;
      if (!led->declared.count(key)) led->undeclared.insert(key);
      if (term.second != 0) ++led->given[key];
    }
  }
  if (!std::isfinite(r.reward)) { r.reward = 0; r.terminal = true; }
  r.timeout = !r.terminal && step_ + length_start_ >= max_steps_;
  return_ += r.reward;
  // A shove after the reward, before the next observation (mjlab's step: rewards, then the interval
  // events): the reward scores what the action did, the policy sees the shove.
  if (task_->randomize && step_ >= next_push_) {
    const f32 p = task_->noise.push * push_scale;
    if (p > 0) note_varied("push");
    w.walker_push(duck_, {rng_.uniform(-p, p), rng_.uniform(-p, p), 0});
    next_push_ = step_ + push_interval();
    w.walker_probe(duck_, probe_);
  }
  if (task_->interval_events(w, duck_)) w.walker_probe(duck_, probe_);
  observe();
  return r;
}

// Rebuild the live solver/controller/task state by replaying the current
// episode from its exact pre-reset seed and curriculum. No physics state is
// approximated and no previous completed episode needs replaying.
void DuckEnv::stagger() {
  // torch.randint_like(episode_length_buf, high=max_episode_length): 0 .. max - 1, each as likely.
  length_start_ = min_of(static_cast<i32>(rng_.uniform() * static_cast<f32>(max_steps_)), max_steps_ - 1);
  staggered_ = true;
}

std::vector<u8> DuckEnv::save_episode() const {
  if (!checkpoint_enabled_) return {};
  checkpoint::Writer w;
  w.scalar(u32{3}); w.scalar(reset_rng_); w.scalar(reset_progress_); w.scalar(reset_push_scale_); w.vector(reset_carry_);
  w.scalar(staggered_ ? length_start_ : i32{-1});
  w.scalar(training_progress_); w.scalar(push_scale); w.scalar(rng_.state); w.scalar(return_);
  w.vector(replay_progress_); w.vector(replay_push_); w.vector(replay_actions_);
  w.vector(obs_); w.vector(critic_);
  return std::move(w.bytes);
}

bool DuckEnv::load_episode(const u8* data, std::size_t size) {
  checkpoint::Reader r{data,size};
  u32 version=0; u64 seed=0, expected_rng=0;
  i32 initial=-1, current=-1;
  f32 initial_push=0, current_push=0, expected_return=0;
  std::vector<i32> progress;
  std::vector<f32> pushes, actions, obs, critic;
  std::vector<u8> carry;   // (version 1 has none: what the task carried was not saved)
  i32 length_start=-1;     // (version 3: what a staggered episode's length began at, -1 for any other)
  const auto max=static_cast<std::size_t>(max_steps_);
  if (!r.scalar(version) || version<1 || version>3 || !r.scalar(seed) || !r.scalar(initial) ||
      !r.scalar(initial_push) || (version>=2 && !r.vector(carry,4096)) || (version>=3 && !r.scalar(length_start)) ||
      length_start < -1 || length_start >= max_steps_ || !r.scalar(current) || !r.scalar(current_push) ||
      !r.scalar(expected_rng) || !r.scalar(expected_return) ||
      !r.vector(progress,max) || !r.vector(pushes,max) || !r.vector(actions,max*kActions) ||
      !r.vector(obs,kObs) || !r.vector(critic,critic_.size()) || !r.end() ||
      pushes.size()!=progress.size() || actions.size()!=progress.size()*kActions ||
      obs.size()!=obs_.size() || critic.size()!=critic_.size() || initial < -1 || current < initial ||
      !std::isfinite(initial_push) || !std::isfinite(current_push)) return false;
  for(std::size_t i=0;i<progress.size();++i)
    if(progress[i]<initial || progress[i]>current || (i && progress[i]<progress[i-1]) ||
       !std::isfinite(pushes[i]))return false;
  for(f32 a:actions)if(!std::isfinite(a))return false;
  auto apply=[&](i32 iteration,f32 push){
    if(iteration>=0 && iteration!=training_progress_)task_->progress(iteration);
    training_progress_=iteration;push_scale=push;
  };
  // This method is called only on a fresh environment with the same task.
  if(training_progress_!=-1)return false;
  checkpoint_enabled_=true;
  rng_.state=seed;
  apply(initial,initial_push);
  if(!task_->carry(carry.data(),carry.size()))return false;
  reset();
  if(length_start>=0){
    stagger();   // (the same draw again)
    if(length_start_!=length_start)return false;
  }
  for(std::size_t i=0;i<progress.size();++i){
    apply(progress[i],pushes[i]);
    const Step result=step(actions.data()+i*kActions);
    if(result.terminal||result.timeout)return false;
  }
  apply(current,current_push);
  return rng_.state==expected_rng &&
    std::memcmp(&return_,&expected_return,sizeof(f32))==0 &&
    std::memcmp(obs_.data(),obs.data(),obs.size()*sizeof(f32))==0 &&
    std::memcmp(critic_.data(),critic.data(),critic.size()*sizeof(f32))==0;
}

}  // namespace kern::lehrer
