// A physically defined, isolated motor fixture using stock Box3D and the
// production servo_step. No empirical robot parameters or renderer needed.
#include "kern/game/servo.h"
#include "kern/lehrer/kalibrierung.h"
#include <limits>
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
  // Synthetic replay checks only the refinement machinery; it is not evidence
  // for the original robot or its measured gearbox.
  {
    using namespace kern::lehrer;
    RobotLog invalid;
    assert(!audit_robot_convergence(invalid,xl330_profile()).valid);
    RobotLog log;
    log.observation.assign(2,std::vector<f32>(kObs,0));
    log.action.assign(2,std::vector<f32>(kActions,0));
    auto r=audit_robot_convergence(log,xl330_profile());
    assert(r.valid && r.samples==3);
    assert(std::isfinite(r.coarse.joint_rms) && std::isfinite(r.fine.joint_rms));
    assert(r.coarse.joint_max>=r.coarse.joint_rms && r.fine.joint_max>=r.fine.joint_rms);
    assert(r.coarse.contact_mismatches<=r.samples && r.fine.contact_mismatches<=r.samples);
    log.action[0][0]=std::numeric_limits<f32>::infinity();
    assert(!audit_robot_convergence(log,xl330_profile()).valid);
    assert(compare_robot_log(log,xl330_profile()).ticks==0);
  }
  // Authored mass is physical data, not a side effect of collision geometry.
  // Verify the exact same mass and axial inertia survive all stock body-type
  // and lock changes. Impulses are external test loads, never corrections.
  {
    World w;
    kern::physics::WorldSettings ws; ws.gravity={};
    assert(w.create(ws));
    const Body b=w.create_body(BodySettings{});
    ShapeSettings shape; shape.size={0.1f,0.2f,0.3f};
    const kern::physics::Shape s=w.create_shape(b,shape);
    assert(s.valid());
    const f32 I[6]={0.02f,0.03f,0.04f,0,0,0};
    w.set_mass_data(b,2,{},I);
    const auto check=[&](f32 mass,f32 iz) {
      assert(std::fabs(w.mass(b)-mass)<1e-6f);
      w.set_angular_velocity(b,{}); // independent test initial condition
      w.apply_angular_impulse(b,{0,0,iz});
      assert(std::fabs(w.angular_velocity(b).z-1)<1e-4f);
    };
    check(2,0.04f);
    w.set_body_type(b,BodyType::fixed);
    w.set_body_type(b,BodyType::dynamic);
    check(2,0.04f);
    w.set_body_type(b,BodyType::kinematic);
    w.set_body_type(b,BodyType::dynamic);
    check(2,0.04f);
    MotionLocks locks;
    for (bool& l:locks.angular) l=true;
    w.set_motion_locks(b,locks);
    w.set_motion_locks(b,MotionLocks{});
    check(2,0.04f);
    const kern::physics::Shape extra=w.create_shape(b,shape);
    assert(extra.valid());
    check(2,0.04f);
    w.destroy_shape(extra);
    check(2,0.04f);
    w.set_mass(b,4);
    check(4,0.08f);
    w.destroy_body(b);
    const Body next=w.create_body(BodySettings{});
    assert(w.create_shape(next,shape).valid());
    assert(std::fabs(w.mass(next)-4)>1);
  }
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
