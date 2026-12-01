// Compact, device-independent voltage motor and M6 gearbox loss law.
// Original BAM reference: Rhoban/bam@7aa9bb8c2d6d926fb60972e3de121893a3d7d6ec,
// bam/actuator.py, bam/model.py and bam/params/xl330/m6.json (Apache-2.0).
// The equations below are implemented in Kern's units, without modifying Box3D.
#pragma once
#include <cmath>
#include "kern/core/base.h"
#include "kern/core/dmath.h"

namespace kern::game {

// All losses are passive. Default parameters describe a simple Coulomb bearing.
// Torque, angular speed and viscous coefficient use the same units as the motor.
struct ServoLoss {
  f32 stribeck = 0, motor_load = 0, external_load = 0;
  f32 motor_stribeck = 0, external_stribeck = 0;
  f32 motor_quad = 0, external_quad = 0;
  f32 speed = 1, alpha = 1, viscous = 0;
};
struct ServoLossField { const char* name; f32 ServoLoss::*member; };
inline constexpr ServoLossField kServoLossFields[] = {
  {"stribeck", &ServoLoss::stribeck}, {"motorLoad", &ServoLoss::motor_load},
  {"externalLoad", &ServoLoss::external_load}, {"motorStribeck", &ServoLoss::motor_stribeck},
  {"externalStribeck", &ServoLoss::external_stribeck}, {"motorQuad", &ServoLoss::motor_quad},
  {"externalQuad", &ServoLoss::external_quad}, {"stribeckSpeed", &ServoLoss::speed},
  {"stribeckAlpha", &ServoLoss::alpha}, {"viscous", &ServoLoss::viscous}
};
inline bool valid_servo_loss(const ServoLoss& p) {
  for (const auto& f : kServoLossFields) {
    const f32 v = p.*(f.member);
    if (!std::isfinite(v) || v < 0) return false;
  }
  return p.speed > 0 && p.alpha > 0;
}
inline ServoLoss scale_servo_loss(ServoLoss p, f32 torque, f32 time) {
  p.stribeck *= torque; p.viscous *= torque*time; p.speed /= time;
  p.motor_quad /= torque; p.external_quad /= torque;
  return p;
}
inline ServoLoss vary_servo_friction(ServoLoss p, f32 factor) {
  p.stribeck *= factor; p.motor_load *= factor; p.external_load *= factor;
  p.motor_stribeck *= factor; p.external_stribeck *= factor;
  p.motor_quad *= factor; p.external_quad *= factor;
  return p;
}

// K = V*kt/R * firmware gain, D = kt^2/R, T = V*kt/R at full PWM.
// First saturate the commanded voltage, then subtract back-EMF. The final
// explicit safety ceiling also bounds externally-driven braking torque.
inline f32 voltage_motor_torque(f32 target, f32 q, f32 speed, f32 k, f32 d, f32 limit) {
  if (!std::isfinite(target) || !std::isfinite(q) || !std::isfinite(speed) ||
      !std::isfinite(k) || !std::isfinite(d) || !std::isfinite(limit) ||
      k < 0 || d < 0 || !(limit > 0)) return 0;
  const f64 t = limit;
  const f64 drive = clamp(static_cast<f64>(k)*(static_cast<f64>(target)-q), -t, t);
  return static_cast<f32>(clamp(drive-static_cast<f64>(d)*speed, -t, t));
}

// CPU BAM M6 friction budget at the measured state. Kern passes its available
// external load estimate (gravity on the driven link) and present motor torque;
// unlike MuJoCo it has no public generalized bias/constraint-force vector.
inline f32 motor_friction_budget(const ServoLoss& p, f32 base, f32 motor, f32 external, f32 speed) {
  if (!valid_servo_loss(p) || !std::isfinite(base) || base < 0 ||
      !std::isfinite(motor) || !std::isfinite(external) || !std::isfinite(speed)) return 0;
  const f64 m = motor, e = external, w = speed;
  const f64 s = kern::dm::exp(-kern::dm::pow(std::fabs(w)/p.speed, static_cast<f64>(p.alpha)));
  f64 f = base + std::fabs(e*p.external_load - m*p.motor_load);
  f += s*(p.stribeck + std::fabs(e*p.external_stribeck - m*p.motor_stribeck));
  const int ms = (m > 0) - (m < 0), es = (e > 0) - (e < 0);
  if (ms != es) {
    if (std::fabs(e) < std::fabs(m)) f += s*p.external_quad*e*e;
    if (std::fabs(e) > std::fabs(m)) f += s*p.motor_quad*m*m;
  }
  // Native zero-speed motor enforces stiction and cannot accelerate through zero.
  f += p.viscous*std::fabs(w);
  if (!std::isfinite(f) || f > 3.402823466e38) return 0;
  return static_cast<f32>(f);
}

// Plastic-gear XL330-M288, Pollen's pinned BAM M6 file, not Feetech.
// The nominal supply/gain are defined by the Microduck controller separately.
inline ServoLoss xl330_m6_loss() {
  ServoLoss p;
  p.stribeck = 0.0046763458f;
  p.motor_load = 0.2667860954f; p.external_load = 0.0000085158719f;
  p.motor_stribeck = 0.0000107229184f; p.external_stribeck = 0.0807792898f;
  p.motor_quad = 0.0099724712f; p.external_quad = 0.0049025657f;
  p.speed = 2.8903720941f; p.alpha = 8.6832599076f; p.viscous = 0.0053596683f;
  return p;
}

} // namespace kern::game
