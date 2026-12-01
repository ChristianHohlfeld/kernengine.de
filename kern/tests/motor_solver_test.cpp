// A physically defined, isolated motor fixture using stock Box3D and the
// production servo_step. No empirical robot parameters or renderer needed.
#include "kern/game/servo.h"
#include <cassert>
#include <cmath>
#include <cstdio>

using namespace kern;
using namespace kern::physics;
using namespace kern::game;

namespace {
struct Fixture {
  World world;
  Body housing, output;
  Joint joint;
  explicit Fixture(f32 inertia, f32 speed) {
    kern::physics::WorldSettings ws;
    ws.gravity={};
    ws.enable_sleep=false;
    assert(world.create(ws));
    BodySettings b;
    b.type=BodyType::fixed;
    housing=world.create_body(b);
    assert(world.body_valid(housing));
    b.type=BodyType::dynamic;
    b.enable_sleep=false;
    output=world.create_body(b);
    assert(world.body_valid(output));
    ShapeSettings shape;
    shape.size={0.1f,0.1f,0.1f};
    assert(world.create_shape(output,shape).valid());
    const f32 I[6]={inertia,inertia,inertia,0,0,0};
    world.set_mass_data(output,1,{},I);
    world.set_angular_velocity(output,{0,0,speed}); // initial condition only
    JointSettings js;
    js.type=JointType::revolute;
    js.body_a=housing;
    js.body_b=output;
    joint=world.create_joint(js);
    assert(world.joint_valid(joint));
  }
  f32 speed() const { return world.joint_speed(joint); }
};

f32 decay(f32 inertia,f32 dt,int count) {
  Fixture f(inertia,1);
  ServoActuatorConfig c;
  c.damping=0.1f; c.torque=2; c.electrical.sample_period=0;
  ServoState state;
  f32 last=f.speed();
  for(int n=0;n<count;++n) {
    f.world.step_controlled(dt,1,[&](f32 slice) {
      servo_step(f.world,f.joint,f.housing,f.output,{0,0,1},0,c,state,slice,c.electrical.supply_voltage);
    });
    const f32 now=f.speed();
    // In a purely passive unforced fixture the brake must not add energy
    // or reverse the shaft. Never modify the measured velocity to pass.
    assert(std::isfinite(now) && now>=-1e-5f && now<=last+1e-5f);
    last=now;
  }
  return last;
}
}

int main() {
  // Explicit Euler would produce -9 rad/s on the first step (D*h/J=10).
  // The native torque-limited passive constraint stops the shaft instead.
  assert(std::fabs(decay(0.00001f,0.001f,4))<1e-4f);
  // Where no clamp-to-zero is needed, the split converges to J*w'=-D*w.
  const double exact=std::exp(-1.0);
  const double coarse=std::fabs(decay(0.01f,0.01f,10)-exact);
  const double fine=std::fabs(decay(0.01f,0.005f,20)-exact);
  const double finer=std::fabs(decay(0.01f,0.0025f,40)-exact);
  assert(fine<coarse && finer<fine && finer<0.008);
  // Powered motor remains able to drive; this is not a permanent brake.
  Fixture f(0.01f,0);
  ServoActuatorConfig c;
  c.stiffness=1; c.damping=0.1f; c.torque=2;
  c.electrical.sample_period=0;
  ServoState state;
  f.world.step_controlled(0.001f,1,[&](f32 h) {
    const f32 tau=servo_step(f.world,f.joint,f.housing,f.output,{0,0,1},0.1f,c,state,h,c.electrical.supply_voltage);
    assert(tau>0);
  });
  assert(f.speed()>0);
  std::printf("stock motor: passive stiff decay, analytic convergence errors %.9g %.9g %.9g, powered drive OK\n",coarse,fine,finer);
}
