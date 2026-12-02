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
  ServoElectrical ep; ep.nominal_voltage=10; ep.supply_voltage=10; ep.torque_constant=2;
  const auto stall=motor_electrical(1,0,1,2,ep,10);
  assert(stall.current==1 && stall.torque==2 && stall.voltage==10);
  assert(motor_electrical(1,2,1,2,ep,10).torque==0);
  assert(motor_electrical(0,100,1,2,ep,10).torque==-2);
  // The maximum actuator effort is independent of the nominal voltage
  // used to identify R. BAM chooses the upper training supply bound.
  ep.effort_limit_voltage=12;
  assert(std::fabs(motor_electrical(1,0,1,2,ep,12).torque-2.4)<1e-12);
  assert(motor_electrical(1,0,1,2,ep,10).current==stall.current);
  assert(std::fabs(motor_electrical(1,0,1,2,ep,15).torque-2.4)<1e-12);
  assert(std::fabs(motor_electrical(0,100,1,2,ep,10).torque+2.4)<1e-12);
  ep.effort_limit_voltage=0;
  ep.supply_resistance=1;
  assert(servo_supply_voltage(ep,3)==7);
  assert(std::fabs(motor_electrical(1,0,1,2,ep,7).torque-1.4)<1e-12);
  ep.current_limit=0.25f;
  assert(motor_electrical(1,0,1,2,ep,10).current==0.25);
  assert(motor_electrical(0,100,1,2,ep,10).torque==-0.5);
  // The split is exactly the sampled constitutive law, not another gain.
  // Check positive/negative drives, overspeed, saturation and current limit.
  for (float limit : {0.0f,0.25f,1.0f}) {
    ep.current_limit=limit;
    for (double pwm : {-1.0,-0.5,0.0,0.5,1.0})
      for (double speed : {-100.0,-2.0,-0.5,0.0,0.5,2.0,100.0}) {
        const auto m=motor_electrical(pwm,speed,1,2,ep,10);
        const auto zero=motor_electrical(pwm,0,1,2,ep,10);
        const double signed_drag=speed<0 ? -m.brake_torque : m.brake_torque;
        assert(std::fabs(m.drive_torque-zero.torque)<1e-12);
        assert(std::fabs(m.drive_torque-signed_drag-m.torque)<1e-12);
        assert(m.brake_torque>=0 && m.brake_torque<=4);
        assert(speed!=0 || m.brake_torque==0);
      }
  }
  ep.current_limit=0; ep.sample_period=0;
  ServoState sa,sb;
  for (int n=0;n<10;++n) {
    const auto va=step_motor(sa,ep,1,0,0,2,1,2,0.02,0.01,10);
    const auto vb=step_motor(sb,ep,1,0,0,2,1,2,0.02,0.01,10);
    assert(va.torque==vb.torque && va.current==vb.current);
    assert(va.torque==(n<2 ? 0 : 2));
  }
  ep.encoder_offset=0.5f; ServoState offset;
  assert(step_motor(offset,ep,1,0,0,2,1,2,0,0.01,10).torque==1);
  ep.encoder_offset=0; ep.sample_period=0.02f; ServoState sampled;
  assert(step_motor(sampled,ep,1,0,0,2,1,2,0,0.01,10).torque==2);
  assert(step_motor(sampled,ep,-1,0,0,2,1,2,0,0.01,10).torque==2);
  assert(step_motor(sampled,ep,-1,0,0,2,1,2,0,0.01,10).torque==-2);
  ServoLoss stribeck; stribeck.stribeck=1; stribeck.speed=1; stribeck.alpha=2;
  assert(motor_friction_budget(stribeck,0.1f,0,0,0)>1);
  assert(motor_friction_budget(stribeck,0.1f,0,0,10)<0.101f);
  ep.sample_period=0; ep.feedback_delay=0.02f; ServoState feedback;
  assert(step_motor(feedback,ep,1,0,0,2,1,2,0,0.01,10).torque==2);
  assert(step_motor(feedback,ep,1,1,0,2,1,2,0,0.01,10).torque==2);
  assert(step_motor(feedback,ep,1,1,0,2,1,2,0,0.01,10).torque==2);
  assert(step_motor(feedback,ep,1,1,0,2,1,2,0,0.01,10).torque==0);
  std::puts("motor: DC characteristic, brake bound, bus, current, sampled firmware, deterministic delay, losses and inertia OK");
}
