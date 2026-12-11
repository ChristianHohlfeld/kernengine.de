// Writes a trained actor as ONNX in the shape of Pollen's exported networks (rsl_rl: input "obs"
// [1, n], Sub(mean), Div(std + eps), (Gemm, Elu)*, Gemm, output "actions" [1, m]; opset 17), so
// Kern (parse_onnx_policy), the Studio and the robot's own runtime all load it.
#pragma once

#include "kern/game/servo.h"
#include <string>
#include <utility>
#include <vector>

#include "kern/core/base.h"
#include "kern/lehrer/nn.h"

namespace kern::lehrer {

std::vector<u8> export_onnx(const Mlp& actor, const Normalizer& normalizer,
                            const std::vector<std::pair<std::string, std::string>>& metadata);

/// The Micro Duck's metadata as Pollen's networks carry it (joint names, home pose, observation
/// layout, action scale), plus who trained it and on what.
/// `servo`: the robot it was trained for (its servos' profile: "servo" names it, "robot_mass_kg" what
/// the robot weighed in training - weighed, or the range it was drawn from). The robot's daemon reads
/// "lehrer" and "servo" (kern_robotd; walker.cpp runs a Lehrer's walking network as it was trained).
std::vector<std::pair<std::string, std::string>> micro_duck_metadata(const std::string& task, const game::ServoProfile& servo);

}  // namespace kern::lehrer
