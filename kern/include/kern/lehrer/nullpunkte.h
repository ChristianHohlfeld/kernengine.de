// Self-calibration: a duck finds its own joint zeros and how its IMU is mounted (docs/selbstkalibrierung.md).
//
// A duck that is not calibrated has two things wrong: each joint's zero (what its servo reports is the joint's
// angle plus an error, and it goes to a goal less that error) and the IMU's mounting (it reads gravity in a frame
// turned against the trunk). The servos alone cannot tell: they report against their own zero. What does tell is
// where the body ends up - lying on the floor the duck moves through a fixed sequence of poses, its legs and head
// press against the ground, and how the trunk lies then (the IMU's gravity) depends on the angles the joints
// really have. The Lehrer plays the same sequence on the simulated duck - the model the walking network was
// trained on - and searches the errors with which the simulation measures what the duck measured (CMA-ES: the
// simulation is the function). What it finds is the calibration.
#pragma once

#include <array>
#include <vector>

#include "kern/game/walker.h"
#include "kern/lehrer/env.h"
#include "kern/lehrer/ppo.h"

namespace kern::lehrer {

/// What an uncalibrated duck's sensors have wrong.
struct ZeroError {
  f32 joint[kActions] = {};  // rad: a joint reports its angle plus this, and goes to a goal less this
  f32 mount[3] = {};         // the IMU's turn against the trunk as a rotation vector (rad): it reads in that frame
};

/// What the duck measured over the calibration's moves: per control tick gravity as its IMU reads it and the
/// joints as its servos report them (rad, relative to home) - `kZeroStarts` runs of `kZeroTicks` ticks, one from
/// each way of lying.
constexpr i32 kZeroStarts = 4, kZeroPoses = 6, kZeroPoseTicks = 30, kZeroTicks = kZeroPoses * kZeroPoseTicks;
struct ZeroRecording {
  std::vector<std::array<f32, 3>> gravity;
  std::vector<std::array<f32, kActions>> joint;
};

/// The calibration's moves: what the joints are told (rad, relative to home, as the duck understands them) at
/// `tick` of the run from start `start`, given where they stood when the run began. A fixed sequence of poses
/// around home, the same for every duck - nothing of it depends on how the duck lay or stood before: it is laid
/// down any way on that side, and only the first pose is reached from where its joints happened to be.
void zero_run_goal(i32 start, i32 tick, const f32 began[kActions], f32 goal[kActions]);

/// The moves on the simulated duck with the errors `e`, read as that duck's sensors read. `servo`: its servos'
/// model. `as_laid_down` != 0: a duck somebody laid down - before the moves its joints stand somewhere (drawn
/// from this number), which the search does not know, and its sensors have their noise.
ZeroRecording simulate_zero_run(const ZeroError& e, const game::ServoProfile& servo, u64 as_laid_down = 0);

/// How far two recordings are apart: the mean squared difference of gravity and of the joints over the ticks
/// in which the poses are held.
f64 zero_recording_distance(const ZeroRecording& a, const ZeroRecording& b);

struct ZeroFit {
  ZeroError found;
  f64 distance = 0, distance_uncalibrated = 0;  // to the recording: with what was found, and with no error at all
  i32 evaluations = 0;
};
/// Searches the errors with which the simulated duck measures what `recorded` holds.
ZeroFit fit_zero_error(const ZeroRecording& recorded, const game::ServoProfile& servo, const ParallelFor& run, i32 generations = 100, u64 seed = 1);

}  // namespace kern::lehrer
