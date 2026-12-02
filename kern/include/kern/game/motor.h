// Compact, device-independent voltage motor and M6 gearbox loss law.
// Original BAM reference: Rhoban/bam@62bd8ce12154340be97e06f7f41a0ca8f116d967,
// bam/actuator.py, bam/model.py and bam/params/xl330/m6.json (Apache-2.0).
// The equations below are implemented in Kern's units, without modifying Box3D.
#pragma once
#include <cmath>
#include <vector>
#include "kern/core/base.h"
#include "kern/core/dmath.h"
#include "kern/math/math.h"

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

// Firmware and supply parameters are in real SI units, independent of world scale.
// K, D and T are the nominal mechanical coefficients in the existing profile:
// R = kt*Vnom/T, ke = D*R/kt, PWM position gain = K/T. This is a one-to-one
// electrical parameterization (for known Vnom and kt), not a second actuator law.
struct ServoElectrical {
  f32 nominal_voltage = 7.4f, torque_constant = 1.0f;
  f32 supply_voltage = 7.4f, supply_resistance = 0, undervoltage = 0;
  f32 current_limit = 0; // 0: no firmware current limit (as in plastic XL330 training)
  // Effort ceiling expressed as the equivalent stall voltage, independent
  // of nominal_voltage which identifies winding resistance. Zero = nominal.
  f32 effort_limit_voltage=0;
  f32 encoder_offset = 0, sample_period = 0.005f, feedback_delay = 0;
  f32 integral_gain = 0, derivative_gain = 0; // PWM / (rad*s), PWM / (rad/s)
};
struct ServoElectricalField {
  const char* name;
  const char* level_key;
  f32 ServoElectrical::*member;
  f32 lo, hi;
};
inline constexpr ServoElectricalField kServoElectricalFields[] = {
  {"nominalVoltage","servoNominalVoltage",&ServoElectrical::nominal_voltage,0.001f,1000},
  {"torqueConstant","servoTorqueConstant",&ServoElectrical::torque_constant,1e-8f,1e6f},
  {"supplyVoltage","servoSupplyVoltage",&ServoElectrical::supply_voltage,0,1000},
  {"supplyResistance","servoSupplyResistance",&ServoElectrical::supply_resistance,0,1e4f},
  {"undervoltage","servoUndervoltage",&ServoElectrical::undervoltage,0,1000},
  {"currentLimit","servoCurrentLimit",&ServoElectrical::current_limit,0,1e6f},
  {"effortLimitVoltage","servoEffortLimitVoltage",&ServoElectrical::effort_limit_voltage,0,1000},
  {"encoderOffset","servoEncoderOffset",&ServoElectrical::encoder_offset,-100,100},
  {"samplePeriod","servoSamplePeriod",&ServoElectrical::sample_period,0,1},
  {"feedbackDelay","servoFeedbackDelay",&ServoElectrical::feedback_delay,0,1},
  {"integralGain","servoIntegralGain",&ServoElectrical::integral_gain,0,1e6f},
  {"derivativeGain","servoDerivativeGain",&ServoElectrical::derivative_gain,0,1e6f}
};
inline bool valid_servo_electrical(const ServoElectrical& p) {
  for (const auto& f : kServoElectricalFields) {
    const f32 v = p.*(f.member);
    if (!std::isfinite(v) || v < f.lo || v > f.hi) return false;
  }
  return p.undervoltage <= p.supply_voltage;
}
inline bool same_servo_supply(const ServoElectrical& a, const ServoElectrical& b) {
  return a.supply_voltage == b.supply_voltage && a.supply_resistance == b.supply_resistance &&
         a.undervoltage == b.undervoltage;
}
inline f64 servo_supply_voltage(const ServoElectrical& p, f64 previous_bus_current) {
  if (!valid_servo_electrical(p) || !std::isfinite(previous_bus_current)) return 0;
  // Ideal bridge input current is signed. No regenerative voltage rise is
  // modeled; that requires battery charge/overvoltage data.
  const f64 v = static_cast<f64>(p.supply_voltage) - p.supply_resistance*max_of(0.0,previous_bus_current);
  return v >= p.undervoltage ? max_of(0.0,v) : 0.0;
}
struct MotorElectricalSample {
  f64 duty=0, voltage=0, current=0, bus_current=0, torque=0;
  // Zero-speed voltage drive and physical back-EMF drag, both at the
  // sampled PWM command. The latter is a nonnegative torque magnitude.
  f64 drive_torque=0, brake_torque=0;
};
inline MotorElectricalSample motor_electrical(f64 requested_pwm, f64 speed, f64 d, f64 t,
                                              const ServoElectrical& p, f64 bus_voltage) {
  MotorElectricalSample out;
  if (!valid_servo_electrical(p) || !std::isfinite(requested_pwm) || !std::isfinite(speed) ||
      !std::isfinite(d) || !std::isfinite(t) || !std::isfinite(bus_voltage) ||
      d < 0 || !(t > 0) || !(bus_voltage > 0)) return out;
  const f64 kt = p.torque_constant, resistance = kt*p.nominal_voltage/t;
  const f64 emf = d*resistance/kt*speed;
  if (!std::isfinite(resistance) || !(resistance > 0) || !std::isfinite(emf)) return out;
  f64 zero_pwm=requested_pwm;
  if (p.current_limit > 0) {
    const f64 span = resistance*p.current_limit;
    zero_pwm=clamp(zero_pwm,-span/bus_voltage,span/bus_voltage);
    requested_pwm = clamp(requested_pwm,(emf-span)/bus_voltage,(emf+span)/bus_voltage);
  }
  out.duty = clamp(requested_pwm,-1.0,1.0);
  out.voltage = bus_voltage*out.duty;
  out.current = (out.voltage-emf)/resistance;
  out.bus_current = out.duty*out.current;
  // Output force range, including externally driven braking. The electrical
  // current remains the DC-model result; the torque ceiling is explicit.
  const f64 effort_limit=p.effort_limit_voltage>0 ? t*p.effort_limit_voltage/p.nominal_voltage : t;
  const f64 mechanical_limit=p.current_limit>0 ? min_of(effort_limit,kt*p.current_limit) : effort_limit;
  out.torque = clamp(kt*out.current,-mechanical_limit,mechanical_limit);
  // At a frozen command the bounded DC torque is non-increasing in
  // shaft speed. At that speed, drive minus signed brake equals torque.
  // Compute both here so invalid electrical samples also fail closed.
  out.drive_torque=clamp(kt*((bus_voltage*clamp(zero_pwm,-1.0,1.0))/resistance),
                         -mechanical_limit,mechanical_limit);
  out.brake_torque=std::fabs(out.torque-out.drive_torque);
  if (!std::isfinite(out.current) || !std::isfinite(out.bus_current) ||
      !std::isfinite(out.drive_torque) || !std::isfinite(out.brake_torque)) return {};
  return out;
}
inline f32 voltage_motor_torque(f32 target, f32 q, f32 speed, f32 k, f32 d, f32 limit) {
  if (!std::isfinite(target) || !std::isfinite(q) || !std::isfinite(k) || k < 0 || !(limit > 0)) return 0;
  const ServoElectrical p;
  return static_cast<f32>(motor_electrical(static_cast<f64>(k)*(static_cast<f64>(target)-q)/limit,
                                          speed,d,limit,p,p.supply_voltage).torque);
}

// Fixed-tick initialized ring; no wall clock, no uninitialized history.
struct ServoDelayLine {
  std::vector<f64> samples;
  std::size_t next = 0;
  f64 push(std::size_t lag, f64 input, f64 initial) {
    if (lag == 0) return input;
    if (samples.size() != lag) { samples.assign(lag,initial); next=0; }
    const f64 delayed=samples[next]; samples[next]=input;
    if (++next==samples.size()) next=0;
    return delayed;
  }
};
struct ServoState {
  ServoDelayLine commands, positions, speeds;
  u64 tick=0;
  f64 requested_pwm=0, integrated_error=0, initial_position=0, initial_speed=0;
  MotorElectricalSample electrical;
};
inline std::size_t servo_ticks(f64 seconds, f64 dt) {
  if (!(dt > 0) || !std::isfinite(dt) || !std::isfinite(seconds) || seconds < 0) return 0;
  return static_cast<std::size_t>(clamp(std::floor(seconds/dt+0.5),0.0,65536.0));
}
inline MotorElectricalSample step_motor_at_speed(ServoState& s,const ServoElectrical& p,f64 target,f64 q,f64 speed,
                                       f64 electrical_speed,f64 k,f64 d,f64 t,f64 delay,f64 dt,f64 bus_voltage) {
  if (!valid_servo_electrical(p) || !std::isfinite(target) || !std::isfinite(q) || !std::isfinite(speed) ||
      !std::isfinite(electrical_speed) || !std::isfinite(k) || !std::isfinite(d) || !std::isfinite(t) || !std::isfinite(delay) ||
      !std::isfinite(dt) || !(dt>0) || k<0 || d<0 || !(t>0) || delay<0 || delay>1) {
    s.electrical={}; return s.electrical;
  }
  if (s.tick==0) { s.initial_position=q; s.initial_speed=speed; }
  const f64 command=s.commands.push(servo_ticks(delay,dt),target,s.initial_position);
  const auto feedback_lag=servo_ticks(p.feedback_delay,dt);
  const f64 measured=s.positions.push(feedback_lag,q,s.initial_position)+p.encoder_offset;
  const f64 measured_speed=s.speeds.push(feedback_lag,speed,s.initial_speed);
  const auto period=max_of(std::size_t{1},servo_ticks(p.sample_period,dt));
  if (s.tick % period == 0) {
    const f64 error=command-measured;
    const f64 proportional=k/t*error-p.derivative_gain*measured_speed;
    // Integrate only if it does not wind farther into PWM saturation.
    const f64 candidate=clamp(s.integrated_error+p.integral_gain*error*dt*period,-1.0,1.0);
    const f64 proposed=proportional+candidate;
    if ((proposed>=-1 && proposed<=1) || (proposed>1 && error<0) || (proposed<-1 && error>0))
      s.integrated_error=candidate;
    s.requested_pwm=clamp(proportional+s.integrated_error,-1.0,1.0);
  }
  ++s.tick;
  s.electrical=motor_electrical(s.requested_pwm,electrical_speed,d,t,p,bus_voltage);
  return s.electrical;
}
inline MotorElectricalSample step_motor(ServoState& s,const ServoElectrical& p,f64 target,f64 q,f64 speed,
                                       f64 k,f64 d,f64 t,f64 delay,f64 dt,f64 bus_voltage) {
  return step_motor_at_speed(s,p,target,q,speed,speed,k,d,t,delay,dt,bus_voltage);
}

// Physical motor state is SI. The existing editor's K/D/T/F fields and loss
// parameters are world-scaled; servo_step performs their single boundary conversion.
struct ServoActuatorConfig {
  f32 stiffness=0, damping=0, friction=0, torque=0;
  ServoLoss loss;
  ServoElectrical electrical;
  f32 scale=1, delay=0;
  // BAM MuJoCo reads qfrc_actuator from the previous completed solve.
  bool previous_motor_load=false;
};

// CPU BAM M6 friction budget at the measured state. Kern passes its available
// external load estimate (subtree gravity and public contact wrenches) and selected motor torque sample;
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

// Exact local inertia about a hinge, for a rigid link with a fixed parent.
// No correction of mass properties and no dynamic torque is generated.
inline f64 axial_link_inertia(f32 mass, Vec3 com, const f32 i[6], Vec3 anchor, Vec3 axis) {
  const f64 x0=axis.x, y0=axis.y, z0=axis.z;
  const f64 norm2=x0*x0+y0*y0+z0*z0;
  if (!(norm2 > 0) || !std::isfinite(norm2) || !(mass > 0)) return 0;
  const f64 norm=std::sqrt(norm2), x=x0/norm, y=y0/norm, z=z0/norm;
  const f64 rx=static_cast<f64>(com.x)-anchor.x, ry=static_cast<f64>(com.y)-anchor.y, rz=static_cast<f64>(com.z)-anchor.z;
  const f64 cx=ry*z-rz*y, cy=rz*x-rx*z, cz=rx*y-ry*x;
  const f64 result=x*x*i[0]+y*y*i[1]+z*z*i[2]+2*(x*y*i[3]+x*z*i[4]+y*z*i[5])+mass*(cx*cx+cy*cy+cz*cz);
  return std::isfinite(result) && result > 0 ? result : 0;
}

} // namespace kern::game
