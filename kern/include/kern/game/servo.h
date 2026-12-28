// Device models: what sits between a command and Box3D (docs/kalibrierung.md).
//
// Box3D stays as it is; what a real device does on top of the rigid-body physics is a small model
// with parameters in real units, kept in a profile. One servo type = one profile; another servo,
// motor or actuator = another profile (and, if its behaviour differs in kind, another model).
// Profiles are calibrated against measurements of the real device (bench logs, kern_lehrer
// --kalibrieren) and checked against held-out logs and whole-robot logs (--abgleich).
//
// The position servo (a Dynamixel XL330 and its kind) as Kern simulates it:
//   torque = clamp(K x (target - angle), -T, T) - D x speed, Coulomb friction F at the joint,
//   the rotor's inertia through the gearbox (armature A) on the joint axis, the command arriving
//   `delay` seconds after it was sent.
// All in real units; the walker scale (game::kWalkerScale) is applied at the Box3D boundary.
#pragma once

#include <string>
#include <string_view>

#include "kern/core/base.h"
#include "kern/game/level.h"
#include "kern/physics/physics.h"

namespace kern::game {

struct ControllerComponent;   // (kern/game/level.h)

/// The IMU chain of ServoProfile::sensor_filter, where it is simulated (the Studio's controller, the Lehrer's ducks): the
/// gyro (reading[0..2]) becomes the median of its last three readings, as kern_robotd feeds it to the walking network.
/// Gravity is not filtered there: the daemon feeds the controller the attitude (robot::ImuData::quat, not its filtered
/// gravity), and the controller computes gravity from it (World::set_walker_feed, drive_walkers). `before` keeps the last
/// two raw readings; with `has_before` false (the first reading) they are this one.
inline void median_of_three(f32 reading[3], f32 before[2][3], bool has_before) {
  for (i32 i = 0; i < 3; ++i) {
    const f32 now = reading[i], a = has_before ? before[0][i] : now, b = has_before ? before[1][i] : now;
    reading[i] = a < b ? (now < a ? a : now < b ? now : b) : (now < b ? b : now < a ? now : a);
    before[0][i] = b;
    before[1][i] = now;
  }
}

struct ServoProfile {
  std::string name = "xl330";
  std::string source;            // where the values come from (a model, a calibration, a log)
  f32 stiffness = 0;             // K, N*m/rad
  f32 damping = 0;               // D, N*m*s/rad (back-EMF + viscous)
  f32 friction = 0;              // F, N*m (Coulomb, at the joint)
  f32 torque = 0;                // T, N*m: the most the servo pushes (stall torque at its voltage)
  f32 armature = 0;              // A, kg*m^2: rotor inertia through the gearbox, on the joint axis
  f32 delay = 0;                 // s: command -> servo
  // How sure the values are: training draws each servo's values within these (relative +-, and a
  // delay range), so that the policy does not depend on what the measurement could not pin down.
  f32 spread_stiffness = 0, spread_damping = 0, spread_friction = 0, spread_torque = 0, spread_armature = 0;
  f32 delay_min = 0, delay_max = 0;
  // With a motor model: the battery (V; 0: the model's), its sag under load (V per N*m of all servos
  // on the bus; negative: the model's) and a factor on the gearbox's friction budget - and the ranges
  // training draws the battery and its sag from (per robot; max below min: not drawn). The friction's
  // factor is drawn within spread_friction.
  f32 voltage = 0, voltage_drop = -1, friction_scale = 1;
  f32 voltage_min = 0, voltage_max = 0, voltage_drop_min = 0, voltage_drop_max = -1;
  /// The range training draws the gearbox's friction factor from (per robot; max below min: within
  /// spread_friction about friction_scale instead).
  f32 friction_scale_min = 0, friction_scale_max = -1;
  /// The gear play, half its range in rad (0: the robot model's own, the Micro Duck's +-1 degree). It
  /// is in the robot where training has it (Task::gear_play).
  f32 play = 0;
  /// What the whole robot weighs when it is built with this servo (kg; 0: the robot model's own
  /// weight, built with its own servo). The difference is carried where the servos sit
  /// (set_micro_duck_servo). robot_mass: this robot's, weighed; until it is, training draws the
  /// weight per robot from robot_mass_min .. robot_mass_max (max below min: not drawn), and a robot
  /// that nothing is drawn for has the middle.
  f32 robot_mass = 0, robot_mass_min = 0, robot_mass_max = -1;
  /// Where that weight sits, measured on the built robot without taking it apart: what a scale shows under
  /// the front ends of its soles while it stands level in its home pose, the back ends on something as high
  /// (kg; 0: not measured). With robot_mass it says how far forward the centre of mass is; what differs
  /// from the model is taken as the trunk's, where the battery and the board are (duck_balance).
  f32 robot_toes = 0;
  /// What of it the head is (kg; 0: not measured, the model's): everything the neck's first joint carries - neck, head
  /// and beak. What differs from the model sits in the head's own
  /// link, and the trunk has that much less: the whole weight stays robot_mass.
  f32 robot_head = 0;
  /// ... and where its centre of mass is, against the model's in the home pose (m, forward and up; 0: as the model has it).
  f32 robot_head_forward = 0, robot_head_up = 0;
  /// Until the head is measured, training draws it per robot: its weight within robot_head +- robot_head_spread (kg), its
  /// centre of mass within +- robot_head_place of where it is given, forward and up (m). 0: nothing is drawn. A robot that
  /// nothing is drawn for has the middle.
  f32 robot_head_spread = 0, robot_head_place = 0;
  /// How the built robot's readings reach its controller, for training on it. sensor_delay_max: everything it senses (IMU,
  /// joint angles and speeds) comes up to this much later than in the simulation (s, on top of the recipe's own; drawn per
  /// episode in whole control ticks). sensor_filter 1: the gyro is the median of its last three readings, as kern_robotd
  /// feeds it to the network (robot::ImuDecoder; gravity it feeds unfiltered) - a turn that speeds up is seen a tick late. The median belongs to
  /// the robot, not to the randomisation: the clean robot of the checks and the Studio's simulated duck have it too
  /// (median_of_three). 0: neither.
  f32 sensor_delay_max = 0, sensor_filter = 0;
  /// The motor model that drives the joint (servo_motor: "xl330-m6"), "" for the spring law above.
  /// With a motor model, stiffness, damping, friction and torque are not used.
  std::string motor;
};

/// A voltage-controlled DC servo as Rhoban's BAM models it (better-actuator-models, the model "m6";
/// docs/referenzvergleich.md): the firmware's P loop gives a PWM duty from the angle error, the
/// battery a voltage, the motor a torque less its back-EMF; and the gearbox has friction that grows
/// with what it carries. All in real SI units.
struct ServoMotor {
  const char* name;
  const char* source;
  const char* device;            // the servo it is a model of ("xl330", "hd1910"): two fits of one servo say the same
  f32 kt, resistance;            // N*m/A (and V*s/rad), ohm
  f32 kp, error_gain, max_pwm;   // the firmware's P gain; duty per rad per kp; the duty's limit
  f32 vin, vin_min, vin_drop;    // battery V; its floor under load; V per N*m of all servos on the bus
  f32 friction_base, friction_stribeck;                      // N*m
  f32 load_motor, load_external;                             // friction per N*m of motor / of load
  f32 load_motor_stribeck, load_external_stribeck;           // the same, only near standstill
  f32 load_motor_quad, load_external_quad;                   // per (N*m)^2, near standstill, motor against load
  f32 speed_stribeck, alpha;                                 // rad/s and exponent of the standstill term
  f32 friction_viscous;                                      // N*m*s/rad
  // How the simulator applies the friction budget to a joint with an armature: MuJoCo's frictionloss,
  // a soft row solved once per step (physics::World::set_joint_friction): the rate it takes the
  // joint's speed away at (1/s) and the row's impedance d (softness R = (1 - d) / d x the joint's
  // inverse inertia).
  f32 friction_rate, friction_impedance;
  /// The firmware's goal slew (rad/s; 0: none): a Feetech moves its internal goal toward the
  /// commanded one by at most this much per second (bam/feetech/actuator.py: q_target_smooth,
  /// max_velocity) and closes its P loop on that internal goal. The goal starts where the servo
  /// stands when its torque comes on.
  f32 slew = 0;
};
/// A motor model by its name ("xl330-m6", "hd1910-m6", "hd1910-m6-b", or one registered from a fit:
/// register_servo_fit), nullptr when there is none of that name.
const ServoMotor* servo_motor(std::string_view name);

/// A motor model from a measurement of one's own servos: the file Rhoban BAM's identification writes
/// (bam.fit --actuator sts3215 --model m6: "kt", "R", "error_gain_ratio", "armature", the friction
/// terms, "max_velocity", "model": "m6", "actuator": "sts3215"; "command_delay" if the fit has one,
/// else the built-in hd1910's 6 ms) - a Feetech on the
/// STS3215's firmware law, as the HD-1910 is. Everything the fit does not hold is as for the built-in
/// "hd1910-m6": the firmware gain 5 and 7.4 V the robot runs the servo at, the STS3215's constants,
/// the Micro Duck's battery floor, BAM's stiff friction row. Registered under `name` for the process
/// (servo_motor finds it; a level names it in JointComponent::servo_motor). The same name with the
/// same numbers again is the same motor; with other numbers, or a built-in's name, it is refused.
/// `device`: the servo it is a fit of ("hd1910"). Safe to call from several threads.
struct ServoFit {
  const ServoMotor* motor = nullptr;
  f32 armature = 0;       // kg*m^2 on the joint ("armature")
  f32 command_delay = 0;  // s ("command_delay": what the identification found on its bench)
};
bool register_servo_fit(std::string_view name, std::string_view source, std::string_view device, std::string_view bam_json, ServoFit& out,
                        std::string* error = nullptr);
/// The fit a registered motor model was made of, as compact JSON (BAM's keys); "" for a built-in.
std::string servo_fit_json(std::string_view motor);

/// What a motor model remembers of its joint from the last step (real units).
struct ServoMotorState {
  f32 speed = 0, motor = 0, viscous = 0, external = 0;
  /// What the motor law asked for in the last step, before the simulator's ceiling on it (`motor` is
  /// what the joint got): the battery sags by this (bam/mjlab.py: _prev_motor_torque).
  f32 asked = 0;
  f32 motor_before = 0, friction = 0;  // what the friction budget was reckoned from, and the budget
  /// On a joint with gear play: the firmware reads the angle at the motor's side of the play, as
  /// Pollen's script for its CPU simulator does. false: at the link, where the servo's encoder sits
  /// (and as training has it).
  bool encoder_at_motor = false;
  /// This servo against its model (JointComponent::servo_voltage ...): the battery (V; 0: the
  /// model's), its sag (V per N*m; negative: the model's), a factor on the friction budget.
  f32 voltage = 0, voltage_drop = -1, friction_scale = 1;
  /// The battery the ceiling on the motor's torque is reckoned at (V; 0: this servo's own). Pollen's
  /// simulator never lets a motor give more than its stall torque, voltage x kt / R: its CPU script at
  /// the one battery it runs (scripts/infer_policy.py), training at the highest battery it draws
  /// (bam/mjlab.py edit_spec: forcerange from max(vin_range)).
  f32 voltage_limit = 0;
  /// The firmware's P gain for this step (0: the model's kp). The robot's daemon lowers it while a
  /// robot falls and while it is posed back to standing (game/walker.cpp, robotd's limp-fall).
  f32 gain = 0;
  /// With a goal slew (ServoMotor::slew): the firmware's internal goal, rad. It starts at the angle
  /// the encoder reads in the servo's first step.
  f32 goal = 0;
  bool running = false;
  /// The servo's torque switched off (register "torque enable" 0): the motor gives nothing - no
  /// torque and no back-EMF either, the bridge is open (bam/actuator.py compute_torque: the torque
  /// times torque_enable) - and the gearbox's friction stays. The internal goal goes on following
  /// the command, as BAM's does. BAM's identification drives let the arm fall so (lift_and_drop).
  bool off = false;
};
/// The motor at PWM `duty` and rotor speed `speed` (rad/s) on a battery of `vin` volts (as it sags):
/// what the DC motor law asks for (torque less back-EMF, bam/actuator.py compute_torque) and what the
/// joint is given of it - no more than the stall torque at the battery the simulator's ceiling is
/// reckoned at (ServoMotorState::voltage_limit, else this servo's own battery unsagged). N*m.
struct ServoTorque { f32 asked = 0, given = 0; };
ServoTorque servo_motor_torque(const ServoMotor& motor, const ServoMotorState& state, f32 vin, f32 duty, f32 speed);

/// One step of a joint on a motor model: the motor's torque on the joint for the next step and the
/// gearbox's friction (the joint's motor at speed 0). `bus_load`: the sum of what all servos on its
/// battery gave in the last step (N*m, real). `scale`: the similarity scale the joint is built at
/// (game::kWalkerScale for the walkers, else 1); `step`: the world's step, seconds. Returns the
/// motor's torque (N*m, real).
/// `invweight`: JointComponent::servo_invweight (0: from the joint's own inertia).
f32 servo_motor_step(physics::World& world, const physics::Joint& joint, f32 target, const ServoMotor& motor, ServoMotorState& state, f32 bus_load, f32 scale, f32 step,
                     f32 invweight = 0);

/// The Micro Duck's XL330-M288 as Pollen trains it (BAM "m6" model at 7.4 V, docs/walker.md
/// section 4; delay and spreads as in microduck_rl's randomisation).
ServoProfile xl330_profile();

/// The Micro Duck built with Feetech HD-1910 servos (HD-1910-C001; fanhao375/microduck-replica): the
/// servo is the BAM "m6" fit of LuwuDynamics/xgoduck_rl (params/1910_m6.json, an identification on
/// the STS3215 firmware law, "HLS1910" there) at firmware P 5, with the gear play and the gearbox
/// spread that repository trains it with; the battery is the Micro Duck's own; the robot weighs more
/// than Pollen's (docs/kalibrierung.md, "Der zweite Servo").
ServoProfile hd1910_profile();
/// The same duck on the second fit of its servo that repository carries (params/roulade/1910_m6.json,
/// motor "hd1910-m6-b"): everything of the robot as in hd1910_profile, the servo's own numbers the other
/// fit's. Not what anyone trains with - for a servo that was measured and is nearer to this fit, and to
/// see what a network makes of a servo that is not the one it was trained on.
ServoProfile hd1910_b_profile();
/// A robot's servo profile on a fit of one's own (register_servo_fit): the Micro Duck with HD-1910
/// servos, exactly as hd1910_profile() builds it, on the motor model `name`-m6 of `bam_json` - what
/// training draws around it, the battery and the weight are the robot's, the same. `name`: lower-case
/// letters, digits and '-', not a built-in profile's. The profile's JSON (to_json) carries the fit:
/// a file of it is the whole servo (kern_lehrer --profil file.json; kern/servos/).
bool servo_profile_from_bam_fit(std::string_view name, std::string_view source, std::string_view bam_json, ServoProfile& out, std::string* error = nullptr);
/// The names servo_profile_named knows: "xl330", "hd1910", "hd1910-b".
Span<const std::string_view> servo_profile_names();
/// A servo profile by its name; false when there is none of that name.
bool servo_profile_named(std::string_view name, ServoProfile& out);

/// The Micro Duck that is built and runs Kern (Chris' replica): HD-1910 servos, weighed at 0.782 kg, its head heavier than
/// the model's. One robot, everywhere: the ducks of the example level, of the editor's catalog, of the digital twin, and the
/// networks kern_robotd carries (walker_policy_of) are this one's. The head's numbers are an estimate until it is weighed;
/// training draws around the same ones (kern/servos/hd1910-chris.json, held together by a test).
inline constexpr std::string_view kBuiltDuck = "hd1910-heavy";
ServoProfile built_duck_profile();
/// The robots a duck in a level can be (ControllerComponent::servos): the servo profiles by name, and kBuiltDuck.
bool duck_robot_named(std::string_view name, ServoProfile& out);
/// Makes the duck `trunk` in `level` the robot `name` (as add_micro_duck gives it, it is Pollen's): its servos and weight,
/// and how its controller runs. The built duck's runs as kern_robotd runs it when nobody chose otherwise: the gait alpha and
/// the robot's actions (its velstand falls backwards with this head). False: no robot of that name, nothing is changed.
bool set_duck_robot(Level& level, ActorId trunk, std::string_view name);
/// The gait a robot walks on when nobody chose one: "alpha" for the built duck - kern_robotd's default -, else "velstand".
const char* duck_robot_gait(std::string_view name);

/// A duck's own weights (ControllerComponent::robot_mass, robot_head, robot_head_forward, robot_head_up) lie within these:
/// its whole weight and its head's (kg), and where the head's centre of mass sits from the model's (m, either way).
inline constexpr f32 kDuckBuildMassMin = 0.4f, kDuckBuildMassMax = 1.5f, kDuckBuildHeadMin = 0.15f, kDuckBuildHeadMax = 0.7f;
inline constexpr f32 kDuckBuildHeadPlace = 0.03f;
/// The robot a duck is (ControllerComponent::servos) with the duck's own weights on it. False: no robot of that name.
bool duck_build_of(const ControllerComponent& controller, ServoProfile& out);
/// Puts the duck `trunk`'s weights on its bodies: its robot's with its own on them (duck_build_of), by the law a trained
/// duck is built with (set_micro_duck_servos) - Box3D takes each link's mass, centre of mass and inertia from there.
/// False: no walker there, or no robot Kern knows.
bool set_duck_build(Level& level, ActorId trunk);
/// What a duck of this robot weighs as it is built: weighed, the middle of the range it may weigh, or the model's (0).
f32 duck_build_mass(const ServoProfile& profile);
/// The links of a Micro Duck (trunk, the 14 joints' links, the beak): actors trunk ... trunk + kMicroDuckLinks - 1.
inline constexpr i32 kMicroDuckLinks = 16;
/// The duck an actor of `level` is a part of: its trunk, the actor with the walker's controller; 0: none.
ActorId micro_duck_trunk_of(const Level& level, ActorId id);
/// Is link `link` (0 the trunk ... kMicroDuckLinks - 1) a part of the head: neck, head or beak (ServoProfile::robot_head)?
bool micro_duck_head_link(i32 link);

std::string to_json(const ServoProfile& p);
bool servo_profile_from_json(std::string_view text, ServoProfile& out, std::string* error = nullptr);

/// The servo law for one step (GameWorld::drive_servos and the calibration rig use this one
/// function): Box3D's joint spring toward the target, the error limited so that K x error never
/// exceeds T, and the friction as a motor at speed 0 with F as its maximum torque. Values in the
/// world's units (scaled).
void servo_step(physics::World& world, const physics::Joint& joint, f32 target, f32 stiffness, f32 damping, f32 friction, f32 torque);

/// Gives the Micro Duck `trunk` in `level` the servos of `profile` (all its joints, the rotor
/// inertia on each link, the delay). Its servos are built from xl330_profile() by add_micro_duck.
void set_micro_duck_servos(Level& level, ActorId trunk, const ServoProfile& profile);
/// One servo of it: `link` 1..14 the policy's joints in their order, 15 the mouth (no delay: the
/// delay belongs to the bus and is set by set_micro_duck_servos). `link` 0 is the trunk: no servo
/// turns it, but it carries its share of what a robot built with this servo weighs
/// (ServoProfile::robot_mass: each link by the servos it houses).
void set_micro_duck_servo(Level& level, ActorId trunk, i32 link, const ServoProfile& profile);

/// The Micro Duck standing in its home pose, as this profile builds it (real metres, x forward from the trunk's origin).
struct DuckBalance {
  f32 heel = 0, toe = 0;          // the ends of the soles
  f32 com = 0, height = 0;        // the centre of mass: forward, and over the floor
  f32 model = 0;                  // ... forward, where the model has it for this weight
  f32 head = 0, head_model = 0;   // what the head weighs (neck, head, beak), and what the model has for this weight
  f32 trunk_shift = 0;            // what the trunk's centre of mass is moved by for `com` (robot_toes)
};
DuckBalance duck_balance(const ServoProfile& profile);
/// Can that be a Micro Duck that stands: its weight known, the centre of mass over its soles and within 2.5 cm of the
/// model's (kDuckBalanceMost: further off is a slip of the key or of the scale)? Else false, and `why`.
inline constexpr f32 kDuckBalanceMost = 0.025f;
bool duck_balance_fits(const ServoProfile& profile, std::string* why = nullptr);
/// Can the head of a Micro Duck weigh that (ServoProfile::robot_head)? Else false, and `why`.
bool duck_head_fits(const ServoProfile& profile, std::string* why = nullptr);
/// What the front scale would show were the duck level: it read `toes` (kg) of `mass` with the trunk leaning
/// forward by `lean` (rad: its IMU's gravity) - on a scale and a book of not quite the same height.
f32 duck_toes_level(f32 mass, f32 toes, f32 lean);

}  // namespace kern::game
