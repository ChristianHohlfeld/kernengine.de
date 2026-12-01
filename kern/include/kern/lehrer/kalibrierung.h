// The digital twin's calibration (docs/kalibrierung.md): device profiles from measurements, and how
// far the simulated robot is from the real one.
//
//   1. Bench (Prüfstand): one servo with a known load (an arm with a weight) follows a test signal;
//      its log (time, commanded angle, measured angle) is replayed in Box3D through the same servo
//      bounded torque law the robot runs on (game::servo_step) - the rig, built at the walker scale. CMA-ES fits
//      the profile until the simulated angles meet the measured ones; logs held out of the fit
//      show whether it generalises.
//   2. Whole robot (Abgleich): a log of the real duck (what its policy observed and commanded each
//      tick) is replayed in the simulation with the same commands; the difference per sensor is the
//      remaining distance to the real world. It shrinks as the profiles get better.
#pragma once

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "kern/game/servo.h"
#include "kern/lehrer/env.h"

namespace kern::lehrer {

/// What hangs on the servo on the bench (real units): an arm whose centre of mass is `arm` metres
/// from the axis, `mass` kg, `inertia` kg*m^2 about its centre of mass (about the axis direction).
/// With `horizontal_axis` gravity loads it (a pendulum); otherwise it only has inertia.
struct ServoLoad {
  f32 mass = 0.05f, arm = 0.05f, inertia = 1e-5f;
  bool horizontal_axis = true;
};

/// One bench log: samples in time order. Angles in radians, 0 = arm hanging straight down (with a
/// horizontal axis) or wherever the servo's zero is.
struct ServoElectricalMeasurement {
  f64 speed=0, pwm=0, voltage=0, motor_current=0, bus_current=0;
};
// A real measured bench model, including its load, housing, bearings and
// tooth geometry. Each experiment may have its own level. No generated substitute.
struct ServoRig {
  game::Level level;
  game::ActorId output=0;
  std::size_t joint=0;
};
struct ServoLog {
  std::string name;
  ServoLoad load;
  std::vector<f32> time, target, angle;
  // Measured kinematics, terminal supply voltage and torque-enable command.
  // Empty vectors retain the historical three-column bench convention.
  std::vector<f32> measured_speed, measured_voltage;
  std::vector<u8> powered;
  f32 gain_scale=1; // logged firmware P gain / profile's reference P gain
  // Optional synchronized winding/bridge and total supply measurements.
  std::vector<ServoElectricalMeasurement> electrical;
  f64 open_circuit_voltage=0; // measured, 0 if not supplied
  std::shared_ptr<const ServoRig> rig; // optional explicit model; CSV stays measurement-only
};

/// CSV: time,target,angle; or time,target,angle,speed,voltage,enabled;
/// or time,target,angle,speed,pwm,voltage,motor_current,bus_current.
/// The six-column form preserves recorded power-off phases and measured
/// terminal voltage (not an inferred unloaded source); # gain_scale scales K.
/// Extended rows are synchronized SI measurements, not inferred from joint motion. Optional
/// measured # open_circuit_voltage supplies the unloaded source for bus identification. The load comes from
/// comment lines "# mass 0.05", "# arm 0.05", "# inertia 1e-5", "# horizontal 1".
bool parse_servo_log(std::string_view csv, ServoLog& out, std::string* error = nullptr);
std::string servo_log_csv(const ServoLog& log);

/// Replays `log`'s commands on the rig with `profile`: the simulated angle at each sample time.
std::vector<f32> simulate_servo(const game::ServoProfile& profile, const ServoLog& log);
/// Root mean square of simulated - measured angle over the log (radians).
f32 servo_error(const game::ServoProfile& profile, const ServoLog& log);

struct ServoElectricalFit {
  std::size_t samples=0, bus_samples=0;
  bool valid=false, bus_valid=false;
  f64 resistance=0, back_emf=0, voltage_rms=0, bus_resistance=0, bus_voltage_rms=0;
  std::string error;
};
/// Identify V*pwm = R*I + ke*speed using measured winding current and output speed.
/// BAM's reflected SI kt=ke assumption is applied by the calibration, not measured here.
ServoElectricalFit fit_servo_electrical(const std::vector<ServoLog>& logs);

struct CalibrationReport {
  game::ServoProfile profile;
  ServoElectricalFit electrical;
  bool valid=true;
  std::string error;
  f32 fit_rms = 0, fit_rms_before = 0;          // over the logs it was fitted to (radians)
  f32 holdout_rms = 0, holdout_rms_before = 0;  // over the held-out logs (0 if none)
  i32 evaluations = 0;
};

/// Fits gain, friction and delay; angle-only logs can also fit effective damping and torque.
/// Electrical telemetry identifies R and ke first, keeping them fixed during angle fitting.
/// Unsupported reflected armature is never optimized. CMA-ES works in
/// log space around `start`; deterministic for a given seed) and checks the result on `holdout`.
/// `threads` simulations at once.
CalibrationReport calibrate_servo(const game::ServoProfile& start, const std::vector<ServoLog>& fit, const std::vector<ServoLog>& holdout,
                                  i32 generations = 80, u64 seed = 1, i32 threads = 1);

/// A log of the whole robot: per control tick (50 Hz) the 61 observations its policy saw and the 14
/// actions it sent. The robot stands still at home when the log begins.
struct RobotLog {
  std::vector<std::vector<f32>> observation, action;
};
/// CSV: a header, then 61 observation values and 14 actions per line.
bool parse_robot_log(std::string_view csv, RobotLog& out, std::string* error = nullptr);
std::string robot_log_csv(const RobotLog& log);

/// How far the simulation is from a log: the log's actions replayed on the clean simulated robot
/// with `servo`, its observations compared tick by tick (root mean square per sensor group).
struct LogDelta {
  i32 ticks = 0;
  f32 gyro = 0, gravity = 0, joint_pos = 0, joint_vel = 0;  // rad/s, -, rad, rad/s
  f32 joint_pos_each[kActions] = {};
};
LogDelta compare_robot_log(const RobotLog& log, const game::ServoProfile& servo,const game::Level* physical=nullptr);

/// Compare the same open-loop action sequence at three integration resolutions.
/// No policy retraining, physical parameter changes, or release decision.
/// Errors are sampled at the 50 Hz hardware control boundary, in real SI units.
struct ConvergenceDelta {
  f64 position_rms=0, position_max=0;  // m, Euclidean trunk displacement
  f64 orientation_rms=0, orientation_max=0; // rad, sign-invariant quaternion angle
  f64 joint_rms=0, joint_max=0;         // rad
  f64 speed_rms=0, speed_max=0;         // rad/s, actual hinge speed
  f64 joint_max_each[kActions]={};
  u64 contact_mismatches=0;             // samples with any of 4 contact flags different
};
struct ConvergenceReport {
  bool valid=false;
  std::string error;
  u64 samples=0; // including initial state and final state
  ConvergenceDelta coarse, fine; // 16 vs 32, 32 vs 64
};
ConvergenceReport audit_robot_convergence(const RobotLog& log,const game::ServoProfile& servo,
                                          const game::Level* physical=nullptr);

/// A robot log made in the simulation: Pollen's velstand network drives the clean duck with `servo`
/// (standing, then walking forward and turning) for `ticks` ticks. For tests and as the format's
/// example.
RobotLog simulated_robot_log(const game::ServoProfile& servo, i32 ticks);

}  // namespace kern::lehrer
