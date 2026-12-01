// Similarity mapping for small physical robots, not a change of SI units.
// All asset and hardware values are SI. Only the simulation replica is enlarged.
// Gravity acceleration and density remain unchanged under Froude similarity.
#pragma once
#include "kern/core/base.h"
#include <cmath>

namespace kern::game {

struct RobotSimilarity {
  explicit RobotSimilarity(f32 S) : length(S), time(std::sqrt(S)),
    mass(S*S*S), torque(mass*S), inertia(torque*S),
    angular_damping(torque*time) {}
  f32 length, time, mass, torque, inertia, angular_damping;
  bool valid() const {
    return length > 0 && time > 0 && mass > 0 && torque > 0 && inertia > 0 &&
           std::isfinite(length) && std::isfinite(time) && std::isfinite(mass) &&
           std::isfinite(torque) && std::isfinite(inertia) && std::isfinite(angular_damping);
  }
  f32 linear_velocity() const { return length/time; }
  f32 angular_velocity() const { return 1/time; }
  f32 force() const { return mass; }
  f32 linear_stiffness() const { return mass/length; }
  f32 linear_damping() const { return mass/time; }
  f32 angular_stiffness() const { return torque; }
  f32 frequency() const { return 1/time; }
  f32 energy() const { return torque; }
  f32 power() const { return torque/time; }
};

} // namespace kern::game
