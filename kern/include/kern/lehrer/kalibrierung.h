// The digital twin's calibration (docs/kalibrierung.md): device profiles from measurements, and how
// far the simulated robot is from the real one.
//
//   1. Bench (Prüfstand): one servo with a known load (an arm with a weight) follows a test signal;
//      its log (time, commanded angle, measured angle) is replayed in Box3D through the same servo
//      law the robot runs on (game::servo_step) - the rig, built at the walker scale. CMA-ES fits
//      the profile until the simulated angles meet the measured ones; logs held out of the fit
//      show whether it generalises.
//   2. Whole robot (Abgleich): a log of the real duck (what its policy observed and commanded each
//      tick) is replayed in the simulation with the same commands; the difference per sensor is the
//      remaining distance to the real world. It shrinks as the profiles get better.
#pragma once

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
struct ServoLog {
  std::string name;
  ServoLoad load;
  std::vector<f32> time, target, angle;
};

/// CSV: a header line, then "time,target,angle" per line (seconds, radians). The load comes from
/// comment lines "# mass 0.05", "# arm 0.05", "# inertia 1e-5", "# horizontal 1".
bool parse_servo_log(std::string_view csv, ServoLog& out, std::string* error = nullptr);
std::string servo_log_csv(const ServoLog& log);

/// Replays `log`'s commands on the rig with `profile`: the simulated angle at each sample time.
std::vector<f32> simulate_servo(const game::ServoProfile& profile, const ServoLog& log);
/// Root mean square of simulated - measured angle over the log (radians).
f32 servo_error(const game::ServoProfile& profile, const ServoLog& log);

// ---- an identification drive against the servo's model (docs/roboter.md "Messfahrt") ------------
//
// kern_robotd --messfahrt drives one servo on a pendulum along BAM's trajectories and writes BAM's
// logs. Whether that servo is the one the model describes: each drive's commands are replayed on
// the rig above with the profile's motor model, and the simulated angle is held against the
// measured one. No fit is made here - only the distance to the fit Kern trains with.

/// One drive as BAM logs it (bam/feetech/record.py, robot::bam_record): the pendulum, the firmware's
/// P, the supply, and per reading the time, the commanded and the measured angle (rad, 0 = the arm
/// hanging down), whether the torque was on, and the voltage the servo measured.
struct BamDrive {
  std::string name, trajectory;
  f32 mass = 0, length = 0, arm_mass = 0;   // kg at the arm's end, m, kg of the arm itself
  f32 kp = 32, vin = 7.4f;
  std::vector<f32> time, goal, position, volts;
  std::vector<u8> torque;
};
/// BAM's JSON: a recorded log (entries with "timestamp") or a processed one ("dt", bam/process.py).
bool parse_bam_drive(std::string_view json, BamDrive& out, std::string* error = nullptr);
/// The battery a drive is replayed at: the median of what the servo measured (where that is a
/// battery's, above 4 V), else what the log was told ("vin").
f32 bam_drive_voltage(const BamDrive& drive);
/// The pendulum as the rig's load (bam/testbench.py Pendulum: a point mass at the end of a uniform rod).
ServoLoad bam_drive_load(const BamDrive& drive);
/// Replays `drive` on the rig with `profile`'s motor model - the firmware's P and the battery of the
/// drive, no bus delay, from the first measured angle at rest: the simulated angle at each reading.
/// `offset` (rad): the arm hangs down where the servo reads -offset (the bench's zero is not exactly
/// the plumb line; BAM fits the same number, q_offset). Empty when the profile has no motor model.
std::vector<f32> simulate_bam_drive(const game::ServoProfile& profile, const BamDrive& drive, f32 offset = 0);

/// How far one drive is from the model (rad): the mean absolute difference (BAM's own measure,
/// bam/fit.py), its root mean square and the largest.
struct BamDriveError {
  std::string name, trajectory;
  f32 kp = 0, volts = 0;
  i32 readings = 0;
  f32 mean = 0, rms = 0, worst = 0;
};
/// The verdict over all drives, by the mean absolute difference of all readings.
/// These limits are a first setting: no real HD-1910 has been driven yet. A servo within kBamFits of
/// the model is the servo the network is trained for; one beyond kBamBorderline is another servo.
constexpr f32 kBamFits = 0.020f, kBamBorderline = 0.050f;
enum class BamVerdict { fits, borderline, differs };
struct BamJudgement {
  std::vector<BamDriveError> drives;
  f32 offset = 0;                // the bench's zero against the plumb line, estimated over all drives (rad)
  f32 mean = 0;                  // over all readings of all drives (rad)
  f32 mean_without_offset = 0;   // the same with offset 0: what the estimate took away
  BamVerdict verdict = BamVerdict::differs;
};
/// Judges `drives` against `profile`: one offset for all drives (searched within +-0.15 rad), then
/// each drive's distance. False (and `error`) when there is nothing to judge or the profile has no
/// motor model.
bool judge_bam_drives(const game::ServoProfile& profile, const std::vector<BamDrive>& drives, BamJudgement& out, std::string* error = nullptr);
/// The judgement as text: a line per drive, the offset, the verdict and what follows from it.
std::string bam_judgement_text(const BamJudgement& j, const game::ServoProfile& profile);

struct CalibrationReport {
  game::ServoProfile profile;
  f32 fit_rms = 0, fit_rms_before = 0;          // over the logs it was fitted to (radians)
  f32 holdout_rms = 0, holdout_rms_before = 0;  // over the held-out logs (0 if none)
  i32 evaluations = 0;
};

/// Fits stiffness, damping, friction, torque, armature and delay of `start` to `fit` (CMA-ES in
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
LogDelta compare_robot_log(const RobotLog& log, const game::ServoProfile& servo);

/// A robot log made in the simulation: Pollen's velstand network drives the clean duck with `servo`
/// (standing, then walking forward and turning) for `ticks` ticks. For tests and as the format's
/// example.
RobotLog simulated_robot_log(const game::ServoProfile& servo, i32 ticks);

}  // namespace kern::lehrer
