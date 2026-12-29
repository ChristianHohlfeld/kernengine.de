// Kern's headless Lehrer: the Micro Duck in the engine's own GameWorld (Box3D, the same servos,
// sensors and 50 Hz controller as in Kern Studio), with a learning policy in place of its networks.
// A Task says what is learned (reset, command, reward, end); the DuckEnv runs episodes of it.
// See docs/lehrer.md.
#pragma once

#include "kern/core/dmath.h"
#include <array>
#include <cmath>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "kern/core/base.h"
#include "kern/game/runtime.h"
#include "kern/game/servo.h"
#include "kern/game/walker.h"

namespace kern::lehrer {

/// Small, fast and reproducible (splitmix64): every environment has its own stream.
struct Rng {
  u64 state = 1;
  explicit Rng(u64 seed = 1) : state(seed) {}
  u64 next() {
    u64 z = (state += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
  }
  f32 uniform() { return static_cast<f32>(next() >> 40) * (1.0f / 16777216.0f); }  // [0, 1)
  f32 uniform(f32 lo, f32 hi) { return lo + (hi - lo) * uniform(); }
  f32 normal() {  // standard normal (Box-Muller)
    const f32 u1 = uniform(), u2 = uniform();
    return std::sqrt(-2.0f * kern::dm::log(u1 > 1e-7f ? u1 : 1e-7f)) * kern::dm::cos(6.28318531f * u2);
  }
};

constexpr i32 kObs = 61, kActions = 14;
constexpr f32 kControlDt = 0.02f;  // real seconds per control tick (50 Hz)

/// The probe's ledger (behaviour_probe in kennung.h; docs/lehrer-mag.md, "Die Kennung des Trainers"):
/// what of the training a run exercised. Which randomised quantities it drew from a range
/// (varied_quantities() names them all), and per task which reward terms it declares
/// (Task::reward_terms), gave something other than 0, or gave without declaring them. Only the
/// probe opens one, for its own thread; while none is open, noting costs one test.
struct Ledger {
  std::string task;                       // the probe's name of the task it runs now
  std::map<std::string, i32> varied;      // quantities drawn from a range (how often)
  std::set<std::string> declared;         // "task/term": declared
  std::map<std::string, i32> given;       // "task/term": gave something other than 0 (in how many ticks)
  std::set<std::string> undeclared;       // "task/term": gave a term its task does not declare
};
Ledger*& ledger();
inline void note_varied(const char* name) { if (Ledger* l = ledger()) ++l->varied[name]; }
/// Every quantity the training draws at random (duck_env.cpp): the start, the build, the servos,
/// the battery, the bus, the sensors, the shoves, a task's scene.
const std::vector<const char*>& varied_quantities();

/// One control tick as the task sees it: the state after the last action, in real units.
struct Tick {
  const game::GameWorld::WalkerProbe& probe;
  const f32* action;           // the action just taken
  const f32* previous_action;  // the one before it (action rate)
  i32 step;                    // control ticks since the episode began (1 after the first action)
};

/// What the robot learns. Rewards follow mjlab's convention: the sum of weight x term x dt.
class Task {
 public:
  virtual ~Task() = default;
  virtual std::string name() const = 0;
  /// Extra observations only the critic sees (asymmetric actor-critic), appended to the 61.
  virtual i32 privileged() const { return 0; }
  virtual f32 episode_seconds() const = 0;
  /// The duck's start and the episode's randomisation.
  struct Start {
    f32 yaw = 0, roll = 0, pitch = 0;  // degrees
    f32 dz = 0;                        // real metres above the standing pose
    /// A start that is not standing (a stand-up's: lying, sitting): the trunk turned as `rotation`
    /// says (world frame; yaw, roll and pitch above are not used then) and the 14 servo joints at
    /// `joints` (radians, relative to home) - what a simulator's reset writes into its state.
    bool posed = false;
    Quat rotation;
    f32 joints[kActions] = {};
  };
  /// Randomisation of the episode (matched to Pollen's velocity / kick recipes): noise on what the
  /// actor observes, an encoder bias per joint, shoves at random intervals.
  struct Noise {
    f32 gyro = 0.03f, gravity = 0.01f, joint_pos = 0.001f, joint_vel = 0.25f;  // uniform +-
    f32 encoder_bias = 0.015f;          // per joint and episode, uniform +-
    f32 push_every_min = 3, push_every_max = 6;  // real seconds
    f32 push = 0.3f;                    // real m/s, x and y uniform +-
    // The build, per episode (game::vary_micro_duck): trunk mass and inertia, the trunk's and the
    // head's centre of mass (real metres, uniform +- per axis; the curricula widen them). The
    // servos vary within their device profile's spreads (DuckEnv::servo).
    f32 mass_min = 0.95f, mass_max = 1.05f;
    f32 com = 0.003f, head_com = 0.003f;
    f32 sole_min = 0.7f, sole_max = 1.3f;   // the soles' friction, both the same
    // The gyro and the gravity arrive 0..imu_lag ticks late, each by its own draw - with the noise they were read
    // with (mjlab's observation manager: noise, then the term's DelayBuffer): an episode begins with no lateness,
    // and every imu_lag_period ticks from a random one of the first on, it is drawn anew.
    i32 imu_lag = 1, imu_lag_period = 64;
    // The IMU is not mounted exactly: per episode it is turned about a random axis by up to this
    // many degrees (Pollen's training: 6; the actor's gyro and gravity are read in that frame).
    f32 imu_mount = 6.0f;
  };
  Noise noise;
  bool randomize = true;  // off: the clean robot (evaluation)
  /// What a robot is, once and for all of its episodes - the weight of its trunk, its soles, the errors of its
  /// encoders' zeros and of its IMU's mounting, its battery - as Pollen's recipes draw it (events of mode "startup",
  /// mdp.py _imu_misalignment_quat, BAM's vin_tensor). False: a new robot every episode (Kern's own tasks, trained on a few ducks).
  virtual bool one_robot() const { return false; }
  /// What the recipe draws and weighs as its curricula stand now, by name: the very numbers the task
  /// reckons with (kern_lehrer --rezept, held against Pollen's configuration by tools/referenz/rezept_soll.py).
  virtual std::vector<std::pair<std::string, f32>> settings() const { return {}; }
  virtual Start reset(Rng& rng) = 0;
  /// Build scenario geometry independently in every episode (native, browser and Studio physics).
  /// This is called on a fresh copy of the base Level, before GameWorld::start().
  virtual void scene(game::Level& level, Rng& rng) { (void)level; (void)rng; }
  /// Task-conditioned observations. Only command slots 48..60 may be changed; never expose
  /// privileged physics readings in the actor's IMU or joint slots.
  virtual void augment_observation(f32 o[kObs], const game::GameWorld::WalkerProbe& probe) {
    (void)o; (void)probe;
  }
  /// Whether the last episode ended by meeting the task goal, not by a fall.
  virtual bool succeeded() const { return false; }
  /// Optional 50 Hz pose reference; angles are servo actions relative to home.
  virtual bool reference_action(i32 step, f32 action[kActions]) const { (void)step; (void)action; return false; }
  /// Writes the command slots 48..60 of the observation (the unified layout: twist, head, body) for
  /// control tick `step` of the episode (0 = its first).
  virtual void command(f32 observation[kObs], i32 step) { (void)step; for (i32 i = 48; i < kObs; ++i) observation[i] = 0; }
  virtual void privileged(const game::GameWorld::WalkerProbe& p, f32* out) { (void)p; (void)out; }
  /// Before each action: the clean observation (61, with this task's commands), the state and the
  /// tick (a task that rewards imitation asks its teacher here).
  virtual void before_action(const f32* observation, const game::GameWorld::WalkerProbe& probe, i32 step) { (void)observation; (void)probe; (void)step; }
  /// The reward for the last tick; terminal when the episode failed (no value after it).
  virtual f32 reward(const Tick& t, bool& terminal) = 0;
  /// The names of every term reward() can put into `terms`. The trainer's id is only sure of a
  /// term the probe saw give something (kennung.h): a task names all of its own here.
  virtual std::vector<std::string> reward_terms() const = 0;
  /// The training's progress (PPO iterations so far): curricula ramp weights and ranges with it.
  virtual void progress(i32 iteration) { (void)iteration; }
  /// What the task carries from one episode into the next: a term's memory the recipe keeps across a reset
  /// (StandupTask, VelstandTask: the servos' torque before, for joint_torque_rate_l2). A saved episode holds it as
  /// the episode began (DuckEnv::save_episode), and it is set again before the episode is replayed (load_episode):
  /// without it a replayed episode is not the one trained, and a checkpoint does not continue.
  virtual std::vector<u8> carried() const { return {}; }
  virtual bool carry(const u8* data, std::size_t size) { (void)data; return size == 0; }
  /// The iteration from which progress() changes nothing more (the probe runs the task there too).
  virtual i32 curriculum_end() const { return 1000; }
  /// Whether the robot has gear play at its servos while randomised (Pollen trains most skills on the
  /// backlash model; its velocity recipe on robot_walk.xml, without).
  virtual bool gear_play() const { return true; }
  /// Which of Pollen's collision models the robot trains with (game::DuckCollisions): the velocity
  /// recipe's robot_walk.xml, the velstand recipe's robot_allcollisions.xml, the stand-up recipe's
  /// robot_groundcontact.xml - else Kern's whole duck, as the Studio's (scene).
  virtual game::DuckCollisions collisions() const { return game::DuckCollisions::scene; }
  /// A fixed command for a comparison run (kern_lehrer --trace --kommando): the task holds this twist
  /// (vx, vy m/s, wz rad/s), the head and body commands at 0, and starts level, facing x. False: the
  /// task has no such command.
  virtual bool hold_command(const f32 twist[3]) { (void)twist; return false; }
  /// When an episode's world has started (after reset(), before the first observation).
  virtual void started(game::GameWorld& world, game::ActorId duck) { (void)world; (void)duck; }
  /// After every fixed physics step (real 1 / 200 s; a control tick has four): what a task measures
  /// at the physics' rate (mjlab updates its sensors every sub-step: contact and air time).
  virtual void physics_step(game::GameWorld& world, game::ActorId duck) { (void)world; (void)duck; }
  /// After each control tick's reward, before the next observation - where mjlab runs its interval
  /// events (a task's own shoves). True when it changed the world.
  virtual bool interval_events(game::GameWorld& world, game::ActorId duck) { (void)world; (void)duck; return false; }
  /// The reward terms of the last call, weight x term x dt each (for the report).
  std::vector<std::pair<const char*, f32>> terms;
};

/// The jump (Kern's own skill, docs/lehrer.md): from a stand, leave the ground with both feet as
/// high as it can, land and stand again.
struct JumpDemo;
/// With `demo` and `imitate` > 0 the reward also has the term "imitate": imitate x how close the
/// action is to what the demonstration's teacher would do (vorbild.h; while practising).
std::unique_ptr<Task> make_jump_task(const JumpDemo* demo = nullptr, f32 imitate = 0);
/// Stand still at home (the pipeline's smoke test: quick to learn, easy to check).
std::unique_ptr<Task> make_stand_task();
/// Pollen's velocity recipe (microduck_velocity_env_cfg.py on mjlab 1.3.0), term for term: walk at a
/// commanded velocity, hold a commanded head pose (docs/lehrer.md, "velocity").
std::unique_ptr<Task> make_velocity_task();
/// Pollen's stand-up recipe (standup.cpp; docs/lehrer.md, "standup"): from lying, sitting or
/// standing to the standing pose - the network the runtime calls alpha_stand. `start` holds every
/// episode's start to one family (0 on its front, 1 on its back, 2 sitting, 3 standing, 4 on its
/// side) for an evaluation; -1: the recipe's mix. `plain`: every command at zero (no twist, the head
/// at home, the body at its nominal pose) - the runtime's "get up and stand", what an evaluation asks.
/// `collisions`, `gear_play`: another robot than the recipe's (game::DuckCollisions::standup, Pollen's
/// robot_groundcontact.xml, without play) - the velstand recipe's, for evaluating its network's stand-up
/// on the robot it trained on.
std::unique_ptr<Task> make_standup_task(i32 start = -1, bool plain = false, game::DuckCollisions collisions = game::DuckCollisions::standup,
                                        bool gear_play = false);
/// Pollen's velstand recipe (velstand.cpp; docs/lehrer.md, "velstand"): the one network that walks,
/// stands, falls protectively and gets up - the velocity recipe at its final stage with body control,
/// the recovery layer, the servo protection, the starts lying, crouching and sitting, the toppling
/// shoves, on the robot whose every part collides. Its learner imitates two teachers (distill.h).
/// `walk_only`: for judging its walk (evaluate_walking) - every episode starts upright and no toppling
/// shove comes; the rest is the recipe's.
std::unique_ptr<Task> make_velstand_task(bool walk_only = false);
/// How many ducks can train at once: every duck has a Box3D world of its own, and Box3D keeps its
/// worlds in a table of B3_MAX_WORLDS (128 unless the build sets it; kern/tools/lehrer.sh: 8192).
i32 world_capacity();
/// Runtime-defined scenario JSON; rejected unless the schema and numeric limits are valid.
std::unique_ptr<Task> make_scenario_task(const std::string& spec);
/// Physically tracked keyframe motion, authored using the Studio MouseGrab.
std::unique_ptr<Task> make_motion_task(const std::string& spec);

/// An environment the Lehrer learns in: reset, then observation / step. The actor sees
/// observation() (obs_size), the critic critic() (critic_size, the actor's first).
class Env {
 public:
  virtual ~Env() = default;
  virtual std::vector<u8> save_episode() const { return {}; }
  virtual bool load_episode(const u8*,std::size_t) { return false; }
  virtual i32 obs_size() const = 0;
  virtual i32 critic_size() const = 0;
  virtual i32 action_size() const = 0;
  virtual void reset() = 0;
  /// A training's start (rsl_rl's init_at_random_ep_len, as mjlab's train.py runs every recipe): the episode
  /// just begun counts as if a random part of it had passed (uniform over its length) and times out that
  /// much earlier, so the robots of a training are not all at the same moment of their episodes - a recipe
  /// without an early end would keep them in step forever. Once, after the first reset(); not for a check.
  /// Only the time-out reads it. A term that mjlab gates on episode_length_buf <= 1 (an episode's first
  /// step) still goes by Tick::step: the one step where the two differ is a training's first, and there
  /// mjlab's term begins from its own fresh state, which is what the gate gives.
  virtual void stagger() {}
  virtual const f32* observation() const = 0;
  virtual const f32* critic() const = 0;
  struct Step { f32 reward = 0; bool terminal = false, timeout = false; };
  /// One step with `action`. After a terminal or timeout step the observations show the final
  /// state; the caller resets.
  virtual Step step(const f32* action) = 0;
};

/// One duck on a flat floor in its own GameWorld (no GPU: the renderer stays headless), driven tick
/// by tick from outside: reset, then observation / step.
class DuckEnv : public Env {
 public:
  /// substeps: Box3D sub-steps per fixed step (the Studio runs game::kWalkerSubsteps; a Lehrer
  /// may run fewer for speed, docs/lehrer.md measures what that changes).
  DuckEnv(std::unique_ptr<Task> task, u64 seed, i32 substeps = 0);
  ~DuckEnv();
  DuckEnv(const DuckEnv&) = delete;
  DuckEnv& operator=(const DuckEnv&) = delete;
  Task& task() { return *task_; }
  /// The soles on the contact points CPU MuJoCo picks, not MuJoCo Warp's (game::use_cpu_mujoco_contacts):
  /// for comparisons with Pollen's CPU simulator (tools/referenz/belohnung_soll.py). Before reset().
  void use_cpu_mujoco_contacts();
  i32 obs_size() const override { return kObs; }
  i32 critic_size() const override { return kObs + task_->privileged(); }
  i32 action_size() const override { return kActions; }
  void reset() override;
  void stagger() override;
  /// The actor's observation (61) and the critic's (61 + privileged), at the coming tick.
  const f32* observation() const override { return obs_.data(); }
  const f32* critic() const override { return critic_.data(); }
  /// One control tick (50 Hz real) with `action`.
  Step step(const f32* action) override;
  // Opt-in deterministic replay checkpoint for browser collectors.
  // Record only the current episode, never all prior training.
  void enable_checkpoint() { checkpoint_enabled_ = true; }
  void set_training_progress(i32 iteration) { training_progress_ = iteration; }
  std::vector<u8> save_episode() const override;
  bool load_episode(const u8* data, std::size_t size) override;
  i32 steps() const { return step_; }
  f32 episode_return() const { return return_; }
  game::GameWorld& world();
  game::ActorId duck() const { return duck_; }
  const game::GameWorld::WalkerProbe& probe() const { return probe_; }
  /// The shoves' strength as a share of Task::Noise::push (the curriculum ramps it in).
  f32 push_scale = 1;
  /// The share of episodes in which this training duck is the clean robot (Recipe::clean_share): drawn at each reset,
  /// Task::randomize off for that episode - as the checks, the Studio and kern_robotd's virtual duck have it.
  f32 clean_share = 0;
  /// The servos' device profile (game/servo.h): the clean robot has exactly these values; with
  /// randomisation every servo draws its own rotor within the profile's spreads, and the robot its
  /// gearbox friction, its battery (voltage, sag) and its bus delay, each episode - as Pollen's
  /// training draws them.
  game::ServoProfile servo = game::xl330_profile();

 private:
  void observe();
  i32 push_interval();
  struct Impl;
  std::unique_ptr<Impl> impl_;
  std::unique_ptr<Task> task_;
  Rng rng_;
  game::ActorId duck_ = 0;
  i32 step_ = 0, max_steps_ = 0;
  i32 length_start_ = 0;       // what the episode's length count began at (stagger(); 0 otherwise)
  bool staggered_ = false;     // this episode is one stagger() shortened (saved with it, redone when it is replayed)
  f32 return_ = 0;
  f32 previous_action_[kActions] = {}, last_action_[kActions] = {};
  f32 bias_[kActions] = {};
  i32 next_push_ = 0;
  std::vector<std::array<f32, 6>> imu_;   // the IMU part of the last imu_lag observations (for the delay)
  Quat imu_mount_;             // how this robot's IMU sits against the trunk (Task::Noise::imu_mount)
  i32 imu_lag_[2] = {}, imu_phase_[2] = {};   // gyro, gravity: how late now, and the phase of its next draws
  u64 robot_seed_ = 0;         // what this duck's robot is drawn from (Task::one_robot)
  // The built robot's own chain (ServoProfile::sensor_delay_max, sensor_filter): this episode's delay in ticks, the readings
  // it is taken from (IMU, joint angles, joint speeds), the gyro's last two.
  static constexpr i32 kSensed = 34;
  i32 sensor_lag_ = 0;
  std::vector<std::array<f32, kSensed>> sensed_;
  f32 imu_before_[2][3] = {};
  i32 lag_min_ = -1, lag_max_ = -1;  // the bus delay's range in physics steps, drawn anew each step (-1: the profile's one delay)
  std::vector<f32> obs_, critic_;
  game::GameWorld::WalkerProbe probe_;
  bool checkpoint_enabled_ = false;
  i8 varied_ = -1;             // Task::randomize as the training set it, before clean_share turned it off for an episode
  i32 training_progress_ = -1, reset_progress_ = -1;
  f32 reset_push_scale_ = 1;
  u64 reset_rng_ = 0;
  std::vector<i32> replay_progress_;
  std::vector<f32> replay_push_, replay_actions_;
  std::vector<u8> reset_carry_;   // Task::carried as the episode began
};

}  // namespace kern::lehrer

namespace kern::lehrer {

/// How a policy jumps (Kern's jump task), in the Studio's physics. Per episode: the longest flight
/// (nothing of the duck on the floor), how far the trunk rose while in the air above where it was
/// when the feet left (a jump launches the body; lifting the feet is no jump), the trunk's highest
/// point in the air above its standing height, the most it tilted, whether it fell (or touched the
/// floor with anything but its soles) and whether it stands upright on both soles at the end.
/// A jump counts as real when it flew at least 60 ms, rose at least 5 mm in the air, never tilted
/// more than 30 degrees, never fell and stands at the end.
struct JumpReport {
  i32 episodes = 0, jumps = 0, falls = 0;
  f32 height_mm = 0, rise_mm = 0, flight_s = 0, tilt_deg = 0;  // means over the episodes
  f32 best_height_mm = 0, best_flight_s = 0;
  f32 success() const { return episodes ? static_cast<f32>(jumps) / static_cast<f32>(episodes) : 0.0f; }
};
/// Watches one episode tick by tick (JumpReport's measures).
struct JumpMeter {
  f32 z0 = 0, ground_z = 0, liftoff_z = 0, flight = 0, longest = 0, rise = 0, air_apex = -1, min_up = 1;
  bool started = false, in_air = false;
  i32 ticks = 0;
  void tick(const game::GameWorld::WalkerProbe& p);
  /// Adds the episode to `rep`; true when it was a real jump.
  bool finish(bool fell, const game::GameWorld::WalkerProbe& last, JumpReport& rep) const;
};
/// Divides the sums of finish() into means.
void finish_report(JumpReport& rep);
using ActFn = void (*)(void* user, const f32* observation, f32* action);
/// `randomized`: the training's full variation (build, servos, sensors, start) instead of the clean robot.
JumpReport evaluate_jump(ActFn act, void* user, i32 episodes, u64 seed, i32 substeps = 0, bool randomized = false);

/// Does a walking network walk (the velocity task)? The clean robot, started as Pollen's
/// infer_policy.py starts it, holds each command for `seconds`: standing (0), forward
/// (kWalkForward m/s) and turning in place (kWalkTurn rad/s). Per command: the speed along the start
/// heading, how fast it got away from where it was in whatever direction, and the yaw rate after the first 2 s (from where the trunk went, not from a sensor), the
/// soles' touchdowns per second, and whether it fell (the task's end: tilted beyond 70 degrees).
/// A network that only stands has touchdowns near 0 and no speed on the forward command.
constexpr f32 kWalkForward = 0.3f, kWalkTurn = 0.8f;
struct WalkTrial {
  f32 command[3] = {};
  f32 speed = 0, drift = 0, rate = 0, touchdowns = 0;  // m/s, m/s, rad/s, per second (both soles)
  f32 seconds = 0;                         // how long it held the command (less when it fell)
  bool fell = false;
  i32 self_contact_ticks = 0;              // control ticks in which two of its own parts touched
};
struct WalkReport {
  WalkTrial stand, forward, turn;
  i32 falls() const { return stand.fell + forward.fell + turn.fell; }
};
/// Told to stand it stands: it goes nowhere, neither ahead nor aside, and does not turn (until 29.12.2026 only the
/// speed ahead was judged: a duck turning on the spot at 0.61 rad/s passed for standing).
constexpr f32 kStandDrift = 0.05f, kStandTurn = 0.05f;
bool stands_still(const WalkTrial& t);
struct Recipe;
WalkReport evaluate_walking(ActFn act, void* user, const Recipe& recipe, f32 seconds = 10);
/// The walk as training varies it: `episodes` episodes of the recipe's randomised robot (build, servos,
/// sensors, start, pushes at full strength) with its own commands, each up to `seconds`.
struct WalkSweep {
  i32 episodes = 0, falls = 0, self_contact_ticks = 0;
  i32 self_contact_upright = 0;             // ... of them while it stood upright (tilt under 25 degrees) and not in its last second
  i32 self_contact_falling = 0;             // ... in the last second of an episode that ended in a fall
  f32 seconds = 0;                          // all episodes together, as long as each stood
  f32 speed_error = 0, rate_error = 0;      // mean |measured - commanded| (m/s in its heading, rad/s), after its first 2 s
  f32 speed_commanded = 0, rate_commanded = 0;  // mean |commanded| over the same ticks
};
WalkSweep evaluate_walking_randomised(ActFn act, void* user, const Recipe& recipe, i32 episodes, u64 seed, f32 seconds = 20);
/// The report as the Lehrer shows it (evaluate_training's "velocity" report).
std::string walk_report_json(const WalkReport& r);

/// Does a stand-up network get up (the standup task)? The clean robot starts in each of the recipe's
/// starts - on its front, on its back, sitting, standing, and on its side (on its back, rolled 90
/// degrees: the far end of the recipe's face-up starts) - and has the recipe's episode (6 s), every
/// command at zero (the plain stand: a commanded tilt or crouch is not asked of it here). It is
/// up when the trunk is at kUpHeight or higher and tilted kUpTilt degrees or less from then to the
/// episode's end, for at least its last second; `seconds` is when that began. Both thresholds are
/// set here (the recipe has no pass mark): 1.5 cm under STAND_Z, and a tilt a standing duck does not
/// reach.
constexpr f32 kUpHeight = 0.10f, kUpTilt = 15.0f;
constexpr i32 kStandupStarts = 5;
const char* standup_start_name(i32 start);  // "front", "back", "sitting", "standing", "side"
struct StandupTrial {
  bool up = false;
  f32 seconds = 0;       // when it was up for good (0 when it is not)
  f32 height = 0;        // the trunk's height at the end, m
  f32 tilt = 0;          // its tilt at the end, degrees
  f32 peak_spin = 0;     // the fastest the trunk turned on the way, rad/s (how violent the rise is)
  bool struck = false;   // it had been up and its head met the floor again: too much swing, then up once more or not
};
struct StandupReport {
  StandupTrial trial[kStandupStarts];
  i32 up() const { i32 n = 0; for (const StandupTrial& t : trial) n += t.up; return n; }
};
StandupReport evaluate_standup(ActFn act, void* user, const Recipe& recipe);
/// The stand-up as training varies it at its end: `episodes` episodes of the randomised robot (build,
/// servos, sensors, pushes at full strength) from the recipe's own mix of starts, 6 s each, every
/// command at zero; how many
/// end up, of how many, per kind of start (front, back, sitting, standing).
struct StandupSweep {
  i32 episodes = 0, up = 0;
  i32 struck = 0;        // ... in how many its head met the floor after it had been up (StandupTrial::struck)
  i32 started[4] = {}, got_up[4] = {};
};
StandupSweep evaluate_standup_randomised(ActFn act, void* user, const Recipe& recipe, i32 episodes, u64 seed);
std::string standup_report_json(const StandupReport& r);

}  // namespace kern::lehrer

namespace kern::lehrer {

/// A reproducibility fingerprint: Pollen's velstand network drives the duck for `ticks` control ticks
/// in the Studio's physics, walking forward then turning - the first half of them the clean duck (no
/// randomisation), the second half a duck as training varies it (Task::randomize: gear play, battery,
/// gears, masses, bus delay, sensor noise, pushes). out[t] is a hash over the exact bits of the
/// robot's state after tick t (trunk pose and velocity, every joint angle and speed; of the varied
/// duck also the play angles and the observation). Two builds or platforms are bit-identical exactly
/// when the lists are equal; the first differing index says when they part (docs/lehrer.md,
/// determinism).
std::vector<u64> determinism_fingerprint(i32 ticks);

}  // namespace kern::lehrer
