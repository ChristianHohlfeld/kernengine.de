// Self-calibration: a duck finds its own joint zeros and how its IMU is mounted (docs/selbstkalibrierung.md).
//
// A duck that is not calibrated has two things wrong: each joint's zero (what its servo reports is the joint's
// angle plus an error, and it goes to a goal less that error) and the IMU's mounting (it reads gravity in a frame
// turned against the trunk). The servos alone cannot tell: they report against their own zero. What does tell is
// where the body ends up - lying on the floor the duck moves through a fixed sequence of poses, its legs and head
// press against the ground, and how the trunk lies then (the IMU's gravity) depends on the angles the joints
// really have. The Lehrer plays the same sequence on the simulated duck - the model the walking network was
// trained on - and searches the errors with which the simulation measures what the duck measured (least
// squares: the simulation is the function). What it finds is the calibration.
#pragma once

#include <array>
#include <functional>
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
constexpr i32 kZeroStarts = 2, kZeroSettle = 75, kZeroProbeTicks = 60, kZeroTicks = kZeroSettle + kActions * kZeroProbeTicks;
struct ZeroRecording {
  std::vector<std::array<f32, 3>> gravity;
  std::vector<std::array<f32, kActions>> joint;
};

/// The calibration's moves: what the joints are told (rad, relative to home, as the duck understands them) at
/// `tick` of the run from start `start`, given where they stood when the run began (`began`) and the way of
/// lying the model has for that start (`rest`). First the duck goes to that way of lying and rests - whatever
/// way somebody laid it down, from there on it lies as the model does. Then one joint after the other leaves
/// the rest by a fixed angle, is held, and comes back: each probe begins from the same rest, so none depends on
/// the ones before it.
void zero_run_goal(i32 start, i32 tick, const f32 began[kActions], const f32 rest[kActions], f32 goal[kActions]);

/// The moves on the simulated duck with the errors `e`, read as that duck's sensors read. `servo`: its servos'
/// model. `as_laid_down` != 0: a duck somebody laid down - before the moves its joints stand somewhere (drawn
/// from this number), which the search does not know, and its sensors have their noise.
ZeroRecording simulate_zero_run(const ZeroError& e, const game::ServoProfile& servo, u64 as_laid_down = 0);

/// How far two recordings are apart: the mean squared difference of gravity and of the joints over the ticks
/// in which the poses are held.
f64 zero_recording_distance(const ZeroRecording& a, const ZeroRecording& b);

struct ZeroFit {
  ZeroError found;
  f32 sigma[kActions + 3] = {};  // rad: how sure each is (joints, then the mount), from what is left and how the recording answers to it
  f64 distance = 0, distance_uncalibrated = 0;  // to the recording: with what was found, and with no error at all
  i32 evaluations = 0;
};
/// Finds the errors with which the simulated duck measures what `recorded` holds (least squares on the
/// simulation; at most `rounds` rounds of 38 simulations).
ZeroFit fit_zero_error(const ZeroRecording& recorded, const game::ServoProfile& servo, const ParallelFor& run, i32 rounds = 12,
                       const std::function<void(i32 round, f64 cost, f64 step_deg)>& progress = {});

// ---- the joints by their stops ----------------------------------------------------------------------------------
/// Each joint, one after the other, pressed gently against both ends of its travel while the duck lies on its back:
/// what its servo reports there. The simulated duck has the same ends (the joint's stop, or its own body in the
/// way), so the difference is the joint's zero error - of each joint by itself. The two ends also check each
/// other: on a duck built as the model is, both differ by the same amount; ends that do not (`mismatch`) are not
/// the model's, and that joint's zero is not known this way.
struct StopRecording {
  std::array<f32, kActions> low{}, high{};  // rad, as reported, relative to home
};
StopRecording simulate_stop_run(const ZeroError& e, const game::ServoProfile& servo, u64 as_laid_down = 0);
struct StopFit {
  ZeroError found;
  f32 mismatch[kActions] = {};  // rad: how far a joint's two ends disagree about its zero
};
StopFit fit_stops(const StopRecording& recorded, const game::ServoProfile& servo, i32 rounds = 3);

/// The IMU's mounting, once the joints are known: gravity as the IMU reads it while the duck lies at rest on its
/// back, on its front, and stands on its feet in the home pose. Lying alone does not do: gravity then points along
/// one line, and the turn about that line does not show.
constexpr i32 kAttitudes = 3;
using AttitudeRecording = std::array<std::array<f32, 3>, kAttitudes>;
/// `e.joint`: what is left wrong of the joints.
AttitudeRecording simulate_attitudes(const ZeroError& e, const game::ServoProfile& servo, u64 as_laid_down = 0);
void fit_mount(const AttitudeRecording& recorded, const game::ServoProfile& servo, f32 mount[3]);

}  // namespace kern::lehrer
