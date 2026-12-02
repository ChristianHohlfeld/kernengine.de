// Device models: what sits between a command and Box3D (docs/kalibrierung.md).
//
// Box3D stays as it is; what a real device does on top of the rigid-body physics is a small model
// with parameters in real units, kept in a profile. One servo type = one profile; another servo,
// motor or actuator = another profile (and, if its behaviour differs in kind, another model).
// Profiles are calibrated against measurements of the real device (bench logs, kern_lehrer
// --kalibrieren) and checked against held-out logs and whole-robot logs (--abgleich).
//
// The position servo (a Dynamixel XL330 and its kind) as Kern simulates it:
//   voltage-limited K x position error, minus electrical back-EMF D x speed, bounded by T;
//   native passive friction with BAM gearbox loss budget,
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

struct JointComponent;
/// Apply measured SI parameters without changing physical shaft geometry or masses.
bool apply_servo_profile(JointComponent& joint,const struct ServoProfile& profile);

struct ServoProfile {
  std::string name = "xl330";
  std::string source;            // where the values come from (a model, a calibration, a log)
  f32 stiffness = 0;             // K, N*m/rad
  f32 damping = 0;               // D, N*m*s/rad (electrical back-EMF only)
  f32 friction = 0;              // F, N*m (Coulomb, at the joint)
  ServoLoss loss;                // extra passive losses in real SI units
  ServoElectrical electrical;   // electrical/firmware and bus parameters
  f32 torque = 0;                // T, N*m: the most the servo pushes (stall torque at its voltage)
  f64 armature = 0;              // exact source value; unsupported reflected inertia metadata
  f32 delay = 0;                 // s: command -> servo
  bool previous_motor_load=false; // identified controller's load-sampling convention
  // How sure the values are: training draws each servo's values within these (relative +-, and a
  // delay range), so that the policy does not depend on what the measurement could not pin down.
  f32 spread_stiffness = 0, spread_damping = 0, spread_friction = 0, spread_torque = 0, spread_armature = 0;
  f32 delay_min = 0, delay_max = 0;
  f32 supply_min = 7.4f, supply_max = 7.4f; // episode-level open-circuit voltage
};

/// Nominal plastic-gear XL330-M288 at 7.4 V, pinned BAM M6 parameters.
/// External load is estimated; reflected armature is metadata and blocks hardware release.
ServoProfile xl330_profile();

std::string to_json(const ServoProfile& p);
bool servo_profile_from_json(std::string_view text, ServoProfile& out, std::string* error = nullptr);

/// Voltage-limited motor command, without passive joint friction. Invalid input produces no torque.
/// All parameters are in consistent simulation units; q and speed are radians and rad/s.
f32 bounded_servo_torque(f32 target, f32 q, f32 speed, f32 stiffness, f32 damping, f32 limit);
/// A physically modeled gear train, never an imposed speed ratio. For a
/// declared but unavailable train, pass an invalid handle: active drive fails closed.
struct ServoRotorDrive {
  physics::Joint joint;
  physics::Body housing, rotor;
  Vec3 axis_housing;
  f64 ratio=0; // signed rotor/output speed ratio
  physics::Body output_mesh_peer{}; // last physical shaft, not a velocity constraint
};
/// Stock Box3D: equal and opposite torques on the motor's physical bodies, held over a fixed step.
f32 servo_step(physics::World& world, physics::Joint joint, physics::Body a, physics::Body b,
               Vec3 axis_a, f32 target, const ServoActuatorConfig& config, ServoState& state,
               f32 world_dt, f64 bus_voltage, Span<const physics::Body> subtree = {},
               f32 contact_dt = 0, bool enabled = true, const ServoRotorDrive* drive = nullptr);
/// Single-tick convenience for direct unit tests: calls the same stateful actuator path.
/// axis_a is the hinge axis in body A's local coordinates. Passive Coulomb friction is solved
/// by Box3D's zero-speed motor, independently of the active actuator torque.
f32 servo_step(physics::World& world, physics::Joint joint, physics::Body a, physics::Body b,
                       Vec3 axis_a, f32 target, f32 stiffness, f32 damping, f32 friction, f32 limit,
                       const ServoLoss& loss = {});

/// Gives the Micro Duck `trunk` in `level` the servos of `profile` (all its joints, the rotor
/// inertia metadata on each joint, the delay). Its servos are built from xl330_profile() by add_micro_duck.
void set_micro_duck_servos(Level& level, ActorId trunk, const ServoProfile& profile);
/// One servo of it: `link` 1..14 the policy's joints in their order, 15 the mouth (no delay: the
/// delay belongs to the bus and is set by set_micro_duck_servos).
void set_micro_duck_servo(Level& level, ActorId trunk, i32 link, const ServoProfile& profile);

}  // namespace kern::game
