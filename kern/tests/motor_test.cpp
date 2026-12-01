// Independent analytical checks of the common motor law.
#include "kern/game/motor.h"
#include <cassert>
#include <cstdio>

int main() {
  using namespace kern::game;
  const ServoLoss p = xl330_m6_loss();
  assert(valid_servo_loss(p));
  assert(voltage_motor_torque(10,0,1,2,0.5f,1) == 0.5f);
  assert(voltage_motor_torque(-10,0,-1,2,0.5f,1) == -0.5f);
  assert(voltage_motor_torque(0,0,100,2,0.5f,1) == -1);
  assert(voltage_motor_torque(0,0,-100,2,0.5f,1) == 1);
  const float base = 0.0047711832f;
  assert(std::fabs(motor_friction_budget(p,base,0,0,0)-base-p.stribeck) < 1e-7f);
  assert(motor_friction_budget(p,base,0.5f,0,0) > motor_friction_budget(p,base,0,0,0));
  const float f = motor_friction_budget(p,base,0.8f,-0.5f,1.3f);
  assert(f >= 0);
  assert(std::fabs(f-motor_friction_budget(p,base,-0.8f,0.5f,-1.3f)) < 1e-6f);
  const auto scaled = scale_servo_loss(p,256,2);
  assert(std::fabs(motor_friction_budget(scaled,base*256,0.8f*256,-0.5f*256,1.3f/2)/256-f) < 1e-6f);
  ServoLoss bad = p; bad.speed = 0; assert(!valid_servo_loss(bad));
  const float inertia[6] = {2,3,4,0,0,0};
  assert(axial_link_inertia(2,{1,0,0},inertia,{}, {0,0,1}) == 6);
  assert(axial_link_inertia(2,{1,0,0},inertia,{}, {2,0,0}) == 2);
  assert(axial_link_inertia(2,{1,0,0},inertia,{}, {}) == 0);
  std::puts("motor: voltage, friction, Froude similarity, axial inertia OK");
}
