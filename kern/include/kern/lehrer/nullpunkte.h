// The self-calibration on the simulated duck (docs/selbstkalibrierung.md): where its expected ends come from, and
// the study that holds it against ducks whose errors are known. The moves are kern/robot/self_calib.h's.
#pragma once

#include "kern/game/servo.h"
#include "kern/lehrer/env.h"
#include "kern/robot/self_calib.h"

namespace kern::lehrer {

/// What an uncalibrated duck has wrong. rad: a joint reports its angle plus this and goes to a goal less this;
/// the IMU reads in a frame turned by this quaternion against the trunk.
struct ZeroError {
  f32 joint[kActions] = {};
  Quat mount;
};

/// The probe on the simulated duck, lying on its back. `as_laid_down` != 0: somebody laid it down - its joints
/// stand anywhere (drawn from this number) and its sensors have their noise. `seconds`: how long
/// the moves took.
robot::StopProbe simulate_stops(const ZeroError& e, const game::ServoProfile& servo, const robot::StopTable& table, const bool probed[kActions], u64 as_laid_down = 0,
                                f32* seconds = nullptr);
/// Gravity as its IMU reads it: resting on its back, or standing in the home pose.
void simulate_gravity(bool standing, const ZeroError& e, const game::ServoProfile& servo, u64 noise, f64 gravity[3]);
/// The table of the model (self_calib_table.inc).
robot::StopTable make_stop_table(const game::ServoProfile& servo);

}  // namespace kern::lehrer
