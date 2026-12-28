// Internal types of the game runtime shared by runtime.cpp and soldier.cpp.
#pragma once

#include <unordered_map>
#include <cmath>
#include "kern/core/dmath.h"
#include <memory>

#include "kern/game/runtime.h"
#include "kern/game/servo.h"
#include "kern/game/walker_policy.h"
#include "kern/logic/engine_host.h"

namespace kern::game {

struct GameWorld::Visual {
  u32 mesh = 0;
  u64 key = 0;
  bool visible = true;
  Mat4 world;
};

struct GameWorld::SimBody {
  BodyPlan plan;
  physics::Body body;
  Vec3 scale{1, 1, 1};    // owner's world scale (render)
  bool animated = false;  // kinematic driven by rotator/mover
  physics::Pose prev;     // pose before the last fixed step (render interpolation)
  bool has_prev = false;
};

namespace rt {
constexpr f32 kDegree = 0.017453292519943295f;
inline f32 damp(f32 current, f32 target, f32 rate, f32 dt) { return target + (current - target) * kern::dm::exp(-rate * dt); }
inline f32 wrap180(f32 a) { a = std::fmod(a + 180.0f, 360.0f); if (a < 0) a += 360.0f; return a - 180.0f; }
/// Deterministic hash noise in [-1, 1].
inline f32 noise(u32 x) { x = hash_u32(x); return static_cast<f32>(x & 0xFFFFFF) / static_cast<f32>(0x7FFFFF) - 1.0f; }
}  // namespace rt

struct GameWorld::SimJoint {
  ActorId actor = 0, target = 0;
  physics::Joint joint;
  physics::Body a, b;
  physics::Pose frame_a, frame_b;
  JointKind kind = JointKind::hinge;
  std::size_t index = 0;          // into the actor's joints
  bool broken = false;
  // Hinge servo (JointComponent::servo, see GameWorld::drive_servos): target in radians,
  // stiffness N*m/rad, damping N*m*s/rad, friction and torque limit N*m.
  bool servo = false;
  f32 servo_target = 0, servo_stiffness = 0, servo_damping = 0, servo_friction = 0, servo_torque = 1;
  const ServoMotor* motor = nullptr;  // its motor model (servo.h), null: the spring law
  ServoMotorState motor_state;
  f32 motor_scale = 1;
  f32 motor_invweight = 0;   // JointComponent::servo_invweight
  bool play = false;         // JointComponent::play: gear play between its drive and its link
  physics::World::JointPlay play_def;  // (what it is set to; a posed walker's joints have it taken out meanwhile)
  f32 motor_voltage = 0, motor_voltage_drop = -1, motor_friction_scale = 1;  // JointComponent::servo_voltage ...
  f32 motor_voltage_limit = 0;  // JointComponent::servo_voltage_limit
};

/// A one-shot move of a walker as its controller runs it (walker.cpp): a hard swap to the move's
/// network for its length, then back. The robot's own moves come from its policy set's manifest
/// (and Kern's jump); a motion the level taught (Level::motions) brings its network along.
struct WalkerMove {
  std::string name, file;
  f32 duration = 0;
  bool chain = false;
  f32 command[3] = {0, 0, 0}, unwind[3] = {0, 0, 0};
  f32 unwind_s = 0;
  f32 action_scale = -1;  // < 0: the gait's
  i32 phase_slot = -1;    // >= 0: the network sees the move's phase as cos / sin in this slot and the next
  f32 period = 0;         // seconds per phase cycle
  std::shared_ptr<const WalkerPolicy> net;  // a learned motion's own network (else the one registered as `file`)
};

/// A walker's controller state (walker.cpp): the Micro Duck's velstand policy and its servo bus.
struct Soccer;  // soccer.h
/// The head joints (offsets from home: neck_pitch, head_pitch, head_yaw, head_roll) that point the
/// head camera at `target_in_trunk` (real metres, the trunk's frame), the neck as given (walker.cpp;
/// Pollen's kinematics::head::HeadFk::look_at).
void micro_duck_look_at(const f64 target_in_trunk[3], f64 neck, f64 out[4]);

struct GameWorld::WalkerBrain {
  ActorId actor = 0;
  physics::Body trunk;
  SimJoint* joint[14] = {};        // in the policy's joint order
  i32 decimation = 4, delay = 4;   // physics steps per control tick; command latency in steps
  u64 step = 0;                    // physics steps since start (the control clock)
  f32 action[14] = {};             // the last action (raw network output)
  bool external = false;           // set_walker_external: the Lehrer's action drives
  bool fed = false;                // set_walker_feed: the real robot's sensors in place of the body's
  GameWorld::WalkerFeed feed;
  bool script_timing = false;      // set_walker_script_timing: fed as scripts/infer_policy.py feeds its policy
  std::shared_ptr<const WalkerPolicy> gait;  // set_walker_gait: the walking network in place of velstand (the Lehrer's preview)
  // The trunk at the start of this physics step and of the one before (drive_walkers): Pollen's
  // script reads the gyro from MuJoCo's sensor data and the trunk's attitude from xquat, and both
  // are of the state the last step started with, one physics step older than the joints' angles.
  Quat trunk_now{0, 0, 0, 1}, trunk_before{0, 0, 0, 1};
  Vec3 spin_now{}, spin_before{};
  bool trunk_seen = false;
  physics::Pose pose_origin;       // the trunk where posing began (set_walker_pose_body lifts and pitches from here)
  f32 pose_lift = 0, pose_pitch = 0, pose_lift_to = 0, pose_pitch_to = 0;  // where the body is, and where the hand takes it
  bool pose_moving = false;        // the hand moved the robot in the last step (its rigid speed is still to be taken out)
  bool pose_edit = false;          // set_walker_pose_edit: the trunk pinned, the joints held, a grabbed link free
  bool pose_servo = false;         // ... and the servos drive to pose_hold by their own law (set_walker_pose)
  f32 pose_hold[14] = {};          // the hinge angles held: measured when a link is let go, or a pose shown
  f32 pose_mouth_hold = 0;         // the beak's, held the same way
  f32 external_action[14] = {};
  f32 encoder_bias[14] = {};      // rad: every joint reads this much more than it stands at (set_walker_encoder_bias)
  bool given = false;              // set_walker_targets: the servos' goals as given, no controller
  f32 given_target[14] = {}, given_gain = 1;
  f32 last_obs[61] = {};           // what the controller saw at the last tick
  f32 target[14] = {};             // joint targets of the last control tick (radians)
  f32 joint_speed[14] = {};        // joint speeds of the last control tick (real rad/s)
  f32 command[3] = {}, head[4] = {};  // smoothed twist (vx, vy, wz) and head command
  f32 beak_open = 0;               // real seconds the beak stays open for a call
  std::vector<std::vector<f32>> pending;  // targets on their way to the servos, oldest first
  i32 lag = -1;                    // set_walker_lag: how late the command of the next step arrives (-1: `delay` steps, always)
  i32 lag_sent = 0;                // with a lag: the commands sent since the start, up to the history's length
  PlayInput input;
  bool has_input = false;
  static constexpr i32 kBodies = 16;
  physics::Body bodies[kBodies];   // trunk, the 14 links, the mouth: what its own sensors do not see
  SimJoint* mouth = nullptr;       // the mouth servo (robotd: not part of any policy)
  f32 mouth_open = 0;              // 0 closed (pressed shut) .. 1 open
  f32 servo_strain = 0, servo_drive = 0, servo_speed = 0;  // walker_servo_load, each control tick
  f32 idle_mouth = 0;              // the idle look-around's yawn
  // robotd's controller (walker.cpp): which network drives and its windows; real seconds.
  bool rollers = false;            // roller skates: roller.onnx walks, the crouch is the pick
  bool alpha_gait = false;
  std::string servos = "xl330";  // the robot (ControllerComponent::servos): which networks it walks on
  std::string walking_network, standup_network, velstand_network;   // ... or the ones chosen for it (walker_policy_chosen)
  std::string net_file;              // the file of the network that drove it last (GameWorld::walker_network_file)
  std::shared_ptr<const WalkerPolicy> network(std::string_view role) const {
    return walker_policy_chosen(servos, role, role == "alpha_stand.onnx" ? standup_network : role == "alpha_walking.onnx" ? walking_network : velstand_network);
  }
  // Its IMU as its controller reads it (ServoProfile::sensor_filter): the gyro the median of its last three readings, as
  // kern_robotd feeds it (robot::ImuDecoder). Off for a robot whose profile does not say so.
  bool imu_median = false;
  i32 imu_readings = 0;            // readings so far (the first counts as the ones before it)
  f32 imu_before[2][3] = {};       // the gyro's last two readings
  enum class PickupWatch : u8 { automatic, on, off } pickup_watch = PickupWatch::automatic;  // ControllerComponent::pickup
  bool robot_actions = false;
  bool kern_extras = false;        // ControllerComponent::kern_extras      // the daemon's action scale and low-pass (ControllerComponent::actions)         // alpha_walking + alpha_stand instead of velstand
  enum class Sit : u8 { up, sitting, rising } sit = Sit::up;
  f32 sit_remaining = 0, sit_settle = 0;
  f32 pick_phase = -1;             // ground pick / crouch phase, < 0 when none runs
  i32 skill = -1;                  // the one-shot move running (GameWorld::walker_move), -1 none
  bool skill_unwinding = false;
  f32 skill_remaining = 0, skill_chain = 0;
  f32 previous_target[14] = {};    // the low-pass anchor
  bool has_previous = false;
  u32 robot_held = 0;              // robot buttons held last tick (edges start moves)
  std::string driving = "walk";
  // The voice (robotd sound.rs): this duck's own seed, the wheee ride, what it said last.
  u32 voice_seed = 0, voice_rng = 1, wheee_variant = 0;
  enum class Wheee : u8 { off, start, loop } wheee = Wheee::off;
  f32 wheee_left = 0, beak_trigger = 0;
  bool greeted = false, pad_was = false, chirp_held = false;
  std::string said;
  u32 warm_index = 0;              // warm_walker_voices: the next call to synthesise ahead
  WalkerSensors sensors;
  f64 next_tof = 0;                // simulation time of the next ToF frame
  f32 tilted_for = 0;              // real seconds the trunk has been tipped past the fall limit
  // Who drives (each control tick, in this order): the player's stick, then a Logic command, then
  // the autonomous brain; times are real seconds.
  bool autonomous = true;
  f32 manual_left = 0;             // the player touched the controls this recently
  f32 drive_left = 0, look_left = 0;  // Logic commands (< 0 = until the next one)
  f32 drive_cmd[3] = {}, look_cmd[2] = {}, look_neck = 0;
  // The autonomous brain (walker_brain.cpp).
  struct Brain;
  std::shared_ptr<Brain> brain;
  // robotd's autonomous soccer (walker_brain.cpp, soccer.rs), switched on by the brain's BallPlay
  std::shared_ptr<Soccer> soccer;
  bool soccer_wanted = false;    // the brain is in BallPlay: autonomous soccer on (autod's robot.soccer)
  bool soccer_external = false;  // switched on from outside (walker_soccer: robot.soccer by a pad or a client)
  bool soccer_on = false;        // autonomous soccer has the robot (its twist and head are in auto_cmd, auto_head)
  // Kern's play layer: the learned network for ball and sock (walker_play.cpp).
  struct Play;
  std::shared_ptr<Play> play;
  // The idle look-around (robotd's idle_head.rs, walker_brain.cpp), on top of the head command.
  struct Idle;
  std::shared_ptr<Idle> idle;
  f32 head_age = 0;                // real seconds since something last steered the head
  f32 auto_cmd[3] = {}, auto_head[4] = {};
  f32 auto_head_alpha = 0.2f;            // the head's slew rate the brain asks for (autod: robot.head alpha)
  f32 auto_body[3] = {};                 // body pose z, roll, pitch (real m, rad), while auto_body_active
  bool auto_body_active = false, auto_wheee = false;
  f32 auto_mouth = 0;
  f32 body[3] = {};                      // the smoothed body pose command (observation 57..59)
  f64 petted_until = -1;                 // walker_pet: a hand on it until this simulation time
  i32 heard = 0;                         // walker_hear: 1 a noise, 2 a voice, this tick
  std::string state = "";
  // robotd's answer to a fall (robotd main.rs LimpFall, Landing, StandUp, Parked; duck-control
  // fall.rs FallPredictor - pollen-robotics/microduck @ 600d123, tools/referenz/quelle.json): the
  // robot goes limp while it falls, is posed back to standing when it lies still and handed back
  // to the policy; a stand-up that stalls is posed and handed back again, then parked. Real seconds.
  struct Fall {
    enum class Phase : u8 { idle, limp, posing } phase = Phase::idle;
    f32 since = 0;                         // in this phase
    f32 still_for = 0;                     // Landing: the gyro under the limit this long
    f32 from[14] = {};                     // Posing: where the ramp began
    f32 falling_for = 0, upright_for = 0;  // FallPredictor
    bool armed = false;
    bool watching = false;                 // StandUp: the policy has the robot - is it up in time?
    f32 watch_for = 0, watch_upright_for = 0;
    i32 retries = 0;
    bool parked = false;                   // Parked: out of retries, stiff at home until stood on its feet
    f32 on_feet_for = 0;
    bool was_driving = false;
    f32 stopped_for = 1e9f;                // since the policy last drove (a first start: "long ago")
  } fall;
  // robotd's pick-up watch (robotd pickup.rs, duck-control pickup.rs): the detector's window (the
  // last second of feature rows, a ring), its latch and the pause ramp; real seconds.
  struct Pickup {
    f32 rows[kPickupWindow * kPickupFeatures] = {};
    i32 next = 0, filled = 0, run = 0;
    bool has_previous = false, previous_paused = false, paused = false, was_paused = false;
    f32 previous_target[14] = {}, from[14] = {};
    f32 paused_for = 0, p_held = -1;
  } pickup;
};

/// Kern's play layer's state (walker_play.cpp).
struct GameWorld::WalkerBrain::Play {
  struct Track {
    bool known = false;
    ActorId actor = 0;
    f32 x = 0, y = 0;   // world, real metres
    f32 age = 99;       // real seconds since the detector last reported it
  };
  Track track[2];       // 0 ball, 1 sock
  std::unordered_map<ActorId, f32> rest;  // habituation: seconds left
  bool external = false;
  f32 external_action[GameWorld::kPlayActions] = {};
  f32 action[GameWorld::kPlayActions] = {};  // the last decision
  i64 tick = 0;                              // control ticks since start (a decision every kPlayDecisionTicks)
  bool engaged = false, started_move = false, was_holding = false;
  f32 carry_from[2] = {0, 0}, carry_time = 0;
  f32 still = 0;                             // real seconds both soles have been on the floor (no move running)
  f32 walking = 0;                           // real seconds it has been told forward (+) / back (-)
  ActorId carried = 0;
  DetectorModel detector;
  u64 rng = 1;
  f32 uniform() {  // the detector's noise: deterministic (xorshift64)
    rng ^= rng << 13;
    rng ^= rng >> 7;
    rng ^= rng << 17;
    return static_cast<f32>(rng >> 40) * (1.0f / 16777216.0f);
  }
  f32 normal() {
    const f32 a = max_of(1e-7f, uniform()), b = uniform();
    return std::sqrt(-2 * kern::dm::log(a)) * kern::dm::cos(6.2831853f * b);
  }
};

class GameWorld::LogicHost : public logic::Host {
 public:
  explicit LogicHost(GameWorld& w) : w_(w), objects_(w.world_id_) {}   // (its objects and the actors: one world)
  f64 time() const override { return w_.sim_time_; }
  void print(const std::string& text, bool screen) override {
    w_.events_.push_back("Logic: " + text);
    if (screen) w_.say(text);
  }
  void error(const std::string& text) override { w_.events_.push_back("Logic error: " + text); }
  u32 random() override {
    u32& s = w_.logic_seed_;
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return s;
  }
  void* game() override { return &w_; }
  logic::ActorRef find_actor(std::string_view name) override { return w_.find_actor(name); }
  /// The engine's nodes on the engine itself (kern/logic/engine_host.h): the objects the world's
  /// Blueprints made or were given, by their handles; a call that fails says why.
  bool engine(std::string_view function, const std::vector<logic::Value>& in, std::vector<logic::Value>& out) override {
    if (logic::call_engine(objects_, function, in, out)) return true;
    engine_failed(function);
    return false;
  }
  /// A Blueprint's class calls the engine's functions on the same objects itself (kern/logic/engine_direct.h).
  logic::EngineObjects* engine_objects() override { return &objects_; }
  void engine_failed(std::string_view function) override { error(std::string(function) + ": " + objects_.error); }
  logic::EngineObjects& objects() { return objects_; }

 private:
  GameWorld& w_;
  logic::EngineObjects objects_;
};

}  // namespace kern::game
