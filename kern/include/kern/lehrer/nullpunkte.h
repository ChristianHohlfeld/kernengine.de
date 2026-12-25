// The self-calibration on the simulated duck (docs/selbstkalibrierung.md): where its expected ends come from, and
// the study that holds it against ducks whose errors are known. The moves are kern/robot/self_calib.h's.
#pragma once

#include "kern/game/servo.h"
#include "kern/lehrer/env.h"
#include "kern/robot/end_probe.h"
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
/// The bounded probe (robot/end_probe.h) on a simulated duck lying on its back whose joints end where its parts do -
/// nowhere, where no part ends them. `e`: what is really wrong; `known`, `within`: what the calibration file says of
/// it and how sure that is. `geometry`: its parts are off by up to this (rad, drawn from `seed`).
/// `furthest`: how far any joint went beyond the model's limits (rad).
robot::EndProbe simulate_ends(const ZeroError& e, const game::ServoProfile& servo, const f32 known[kActions], const f32 within[kActions], f32 geometry, u64 seed,
                              f32* seconds = nullptr, f32* furthest = nullptr);
/// How far each hip pitch is off by a duck standing on its soles with the errors `left` still in its joints.
void simulate_standing_hips(const ZeroError& left_wrong, const game::ServoProfile& servo, u64 seed, f32 hips[2]);
/// Gravity as its IMU reads it: resting on its back, or standing in the home pose.
void simulate_gravity(bool standing, const ZeroError& e, const game::ServoProfile& servo, u64 noise, f64 gravity[3]);
/// The table of the model (self_calib_table.inc).
robot::StopTable make_stop_table(const game::ServoProfile& servo);

}  // namespace kern::lehrer
