// The self-calibration on the simulated duck (docs/selbstkalibrierung.md): held against ducks
// whose errors are known. The moves are kern/robot/end_probe.h's.
#pragma once

#include "kern/game/servo.h"
#include "kern/lehrer/env.h"
#include "kern/robot/end_probe.h"

namespace kern::lehrer {

/// What a duck has wrong (rad): a joint reports its angle plus this and goes to a goal less this.
struct ZeroError {
  f32 joint[kActions] = {};
};

/// The bounded probe (robot/end_probe.h) on a simulated duck lying on its back whose joints end where its parts do -
/// nowhere, where no part ends them. `e`: what is really wrong; `known`, `within`: what the calibration file says of
/// it and how sure that is. `geometry`: its parts are off by up to this (rad, drawn from `seed`).
/// `furthest`: how far any joint went beyond the model's limits (rad).
robot::EndProbe simulate_ends(const ZeroError& e, const game::ServoProfile& servo, const f32 known[kActions], const f32 within[kActions], f32 geometry, u64 seed,
                              f32* seconds = nullptr, f32* furthest = nullptr);
}  // namespace kern::lehrer
