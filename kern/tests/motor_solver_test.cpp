// A physically defined, isolated motor fixture using stock Box3D and the
// production servo_step. No empirical robot parameters or renderer needed.
#include "kern/game/servo.h"
#include "kern/lehrer/kalibrierung.h"
#include <limits>
#include "kern/gfx/renderer.h"
#include "kern/game/runtime.h"
#include "kern/game/walker.h"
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
  // A stale or miswired rotor descriptor must not apply torque to one
  // body while commandeering the motor of a different native hinge.
  {
    Fixture f(0.01f,0);
    BodySettings settings; settings.type=BodyType::dynamic; settings.enable_sleep=false;
    const Body other=f.world.create_body(settings), rotor=f.world.create_body(settings);
    const f32 inertia[6]={0.01f,0.01f,0.01f,0,0,0};
    f.world.set_mass_data(other,1,{},inertia);
    f.world.set_mass_data(rotor,1,{},inertia);
    JointSettings js; js.type=JointType::revolute; js.body_a=f.housing; js.body_b=other;
    const Joint other_joint=f.world.create_joint(js);
    assert(f.world.revolute_connects(other_joint,f.housing,other));
    assert(!f.world.revolute_connects(other_joint,f.housing,rotor));
    f.world.set_joint_motor(other_joint,true,2,10);
    ServoRotorDrive bad; bad.joint=other_joint; bad.housing=f.housing; bad.rotor=rotor;
    bad.axis_housing={0,0,1}; bad.ratio=10;
    ServoActuatorConfig c; c.stiffness=1; c.torque=1; c.electrical.sample_period=0;
    ServoState state;
    f.world.step_controlled(0.001f,1,[&](f32 dt) {
      assert(servo_step(f.world,f.joint,f.housing,f.output,{0,0,1},1,c,state,dt,7.4,{},0,true,&bad)==0);
    });
    assert(length(f.world.angular_velocity(rotor))<1e-5f);
    assert(std::fabs(f.speed())<1e-5f);
    assert(f.world.joint_speed(other_joint)>0.5f);
    std::puts("stock motor: miswired rotor rejected; independent hinge unaffected");
  }
  // The output's own gear tooth reaction is not an external load.
  // Use native contact with a known applied torque and an offset surface.
  {
    Fixture f(0.1f,0);
    ShapeSettings tooth; tooth.size={0.2f,0.2f,0.2f}; tooth.center={0.5f,0,0};
    assert(f.world.create_shape(f.output,tooth).valid());
    BodySettings obstacle; obstacle.type=BodyType::fixed;
    obstacle.position={0.5f,0.2f,0};
    const Body peer=f.world.create_body(obstacle);
    tooth.center={};
    assert(f.world.create_shape(peer,tooth).valid());
    for (int i=0;i<8;++i) {
      f.world.apply_torque(f.output,{0,0,1});
      f.world.step(0.001f,1);
    }
    const f32 all=f.world.joint_external_torque(f.joint,{},0.001f);
    assert(std::isfinite(all) && std::fabs(all)>0.01f);
    // The same native contact sample cannot change force just because the
    // next step has a different duration. Zero still excludes contacts.
    assert(std::fabs(f.world.joint_external_torque(f.joint,{},0.004f)-all)<1e-5f);
    assert(std::fabs(f.world.joint_external_torque(f.joint,{},0.00025f)-all)<1e-5f);
    assert(std::fabs(f.world.joint_external_torque(f.joint,{},0))<1e-5f);
    const f32 excluded=f.world.joint_external_torque(f.joint,{},0.001f,peer);
    assert(std::fabs(excluded)<1e-5f);
    assert(std::fabs(f.world.joint_external_torque(f.joint,{},0.001f,f.housing)-all)<1e-5f);
  }
  // The M6 load-dependent loss uses the torque of this command, not the
  // previous slice. From rest, 1 Nm drive and 0.5 Nm passive loss act on
  // I=0.01 kg m^2 for 1 ms: expected angular velocity is 0.05 rad/s.
  {
    Fixture f(0.01f,0);
    ServoActuatorConfig c;
    c.stiffness=1; c.torque=1;
    c.loss.motor_load=0.5f;
    c.electrical.sample_period=0;
    ServoState state;
    f.world.step_controlled(0.001f,1,[&](f32 dt) {
      servo_step(f.world,f.joint,f.housing,f.output,{0,0,1},2,c,state,dt,7.4);
    });
    assert(std::fabs(f.speed()-0.05f)<1e-4f);
    f.world.step_controlled(0.001f,1,[&](f32 dt) {
      servo_step(f.world,f.joint,f.housing,f.output,{0,0,1},2,c,state,dt,7.4,{},0,false);
    });
    assert(std::fabs(f.speed()-0.05f)<1e-4f);
  }
  // BAM's MuJoCo controllers read qfrc_actuator from the previous solve.
  // A 1 Nm command on 0.01 kg m^2 first accelerates by 0.1 rad/s;
  // the next sample includes 0.5 Nm of load loss, giving +0.05 rad/s.
  {
    Fixture f(0.01f,0);
    ServoActuatorConfig c; c.stiffness=1; c.torque=1;
    c.loss.motor_load=0.5f; c.electrical.sample_period=0;
    c.previous_motor_load=true;
    ServoState state;
    for (int i=0;i<2;++i) {
      f.world.step_controlled(0.001f,1,[&](f32 dt) {
        servo_step(f.world,f.joint,f.housing,f.output,{0,0,1},2,c,state,dt,7.4);
      });
      assert(std::fabs(f.speed()-(i==0?0.1f:0.15f))<1e-4f);
    }
    const auto p=xl330_profile(); ServoProfile again;
    assert(p.previous_motor_load && servo_profile_from_json(to_json(p),again));
    assert(again.previous_motor_load);
    assert(again.electrical.effort_limit_voltage==p.supply_max);
    std::puts("stock motor: BAM previous-solve load timing verified");
  }
  // Measured terminal voltage, initial speed, per-run firmware gain and
  // torque-off segments must survive CSV roundtrip and actual bench replay.
  {
    using namespace kern::lehrer;
    ServoLog l,again;
    const char* data="# mass 0.1\n# arm 0.1\n# inertia 0.0001\n# horizontal 0\n# gain_scale 0.5\ntime,target,angle,speed,voltage,enabled\n0,0.5,0,0,5,0\n0.005,0.5,0,0,5,0\n0.01,0.5,0,0,5,0\n";
    assert(parse_servo_log(data,l));
    assert(l.gain_scale==0.5f && l.powered.size()==3 && !l.powered[0]);
    assert(parse_servo_log(servo_log_csv(l),again));
    assert(again.powered==l.powered && again.measured_voltage==l.measured_voltage && again.gain_scale==l.gain_scale);
    auto p=xl330_profile();
    p.delay=0; p.electrical.sample_period=0;
    p.friction=0; p.loss=ServoLoss{};
    const auto off=simulate_servo(p,l);
    assert(off.size()==3 && std::fabs(off.back())<1e-5f);
    l.powered.assign(3,1);
    const auto on=simulate_servo(p,l);
    assert(on.size()==3 && on.back()>1e-5f);
    // A recorded loss of supply is not a request for nominal bus voltage.
    l.measured_voltage.assign(3,0);
    assert(parse_servo_log(servo_log_csv(l),again));
    assert(again.measured_voltage==l.measured_voltage && again.powered==l.powered);
    const auto dropout=simulate_servo(p,again);
    assert(dropout.size()==3 && std::fabs(dropout.back())<1e-5f);
    l.measured_voltage[1]=-1;
    assert(!parse_servo_log(servo_log_csv(l),again));
    assert(simulate_servo(p,l).empty());
    l.measured_voltage[1]=5;
    l.powered[1]=2;
    assert(simulate_servo(p,l).empty());
  }
  // Exact effective collision set of the pinned non-roller VelStand source.
  // Keep the game contact extensions out of its reference morphology.
  {
    kern::game::Level l;
    const auto duck=add_micro_duck_reference(l,{});
    int soles=0,housings=0,filters=0;
    for (const auto& a:l.actors) {
      for (const auto& c:a.colliders) {
        assert(c.shape==kern::game::ColliderShape::hull && !c.points.empty());
        if (c.impact_sound=="builtin:plastic_step") { assert(c.friction==1); ++soles; }
        else { assert(c.friction==0); ++housings; }
        assert(c.surface!="tpu");
      }
      for (const auto& j:a.joints) if (j.kind==kern::game::JointKind::no_collision) {
        assert(a.id==duck+9 && j.target==duck+7); ++filters;
      }
    }
    assert(soles==2 && housings==15 && filters==1);
    kern::game::Level game;
    add_micro_duck(game,{});
    int game_extras=0;
    for (const auto& a:game.actors) for (const auto& c:a.colliders)
      if (c.surface=="tpu" || c.points.empty()) ++game_extras;
    assert(game_extras==4); // two grip pads and two shell proxies
  }
  // An authored physical gear assembly must use its actual geometry, not
  // the gameplay minimum box dimensions; a rejected hull must not disappear.
  {
    kern::game::Level l;
    l.world.gravity={}; l.world.ground=false;
    kern::game::Actor housing; housing.id=1; housing.body=kern::game::BodyComponent{};
    housing.body->motion=kern::game::Motion::fixed;
    l.add(housing);
    for (u64 id:{2ull,3ull}) {
      kern::game::Actor part; part.id=id; part.parent=1;
      part.body=kern::game::BodyComponent{}; part.body->mass=1;
      part.body->inertia[0]=part.body->inertia[1]=part.body->inertia[2]=0.1f;
      kern::game::ColliderComponent tooth; tooth.shape=kern::game::ColliderShape::box; tooth.size={0.005f,0.008f,0.006f};
      part.colliders.push_back(tooth); tooth.center.x=0.1f; part.colliders.push_back(tooth);
      kern::game::JointComponent bearing; bearing.target=1;
      part.joints.push_back(bearing); l.add(part);
    }
    auto& out=l.find(3)->joints[0]; out.servo=true; out.gear_train={{2,10,20,false}};
    assert(kern::game::gear_train_info(l,*l.find(3),out).valid);
    for (const auto& b:kern::game::plan_bodies(l)) if (b.owner==2||b.owner==3) {
      assert(b.shapes.size()==2);
      for (const auto& s:b.shapes) assert(std::fabs(s.size.x-0.005f)<1e-7f);
    }
    l.find(2)->transform.scale={2,1,1};
    assert(!kern::game::gear_train_info(l,*l.find(3),out).valid);
    l.find(2)->transform.scale={1,1,1};
    // Exercise the runtime rejection using ordinary-sized boxes and a hull
    // whose three points are rejected before the public C hull creation call.
    for (u64 id:{2ull,3ull}) for (auto& c:l.find(id)->colliders) c.size={0.05f,0.05f,0.05f};
    kern::game::ColliderComponent flat; flat.shape=kern::game::ColliderShape::hull;
    flat.points={{0,0,0},{1,0,0},{0,1,0}};
    l.find(2)->colliders.push_back(flat);
    for (const auto& issue:kern::game::validate(l)) assert(!issue.error);
    Renderer renderer; renderer.set_headless();
    kern::game::GameWorld world(renderer);
    assert(!world.start(l,kern::game::SimMode::simulate));
    assert(!world.running());
    assert(std::string(last_error()).find("physical scene incomplete")!=std::string::npos);
  }
  // Runtime-level regression: explicit measured zero voltage must never
  // fall back to the live shared bus. Power restore must still drive.
  {
    kern::game::Level l;
    l.world.gravity={}; l.world.ground=false;
    l.world.step_hz=100; l.world.substeps=16;
    kern::game::Actor housing; housing.id=1; housing.body=kern::game::BodyComponent{};
    housing.body->motion=kern::game::Motion::fixed; l.add(housing);
    kern::game::Actor output; output.id=2; output.parent=1;
    output.body=kern::game::BodyComponent{}; output.body->mass=1;
    output.body->inertia[0]=output.body->inertia[1]=output.body->inertia[2]=0.1f;
    output.body->allow_sleep=false; output.body->angular_damping=0;
    kern::game::JointComponent j; j.target=1; j.servo=true;
    j.servo_stiffness=1; j.servo_damping=0; j.servo_friction=0;
    j.max_motor_force=1; j.servo_electrical.sample_period=0;
    output.joints.push_back(j); l.add(output);
    Renderer renderer; renderer.set_headless();
    kern::game::GameWorld world(renderer);
    assert(world.start(l,kern::game::SimMode::simulate));
    f32 angle=0,speed=0;
    assert(world.set_servo_input(2,0,0.5f,true,0));
    world.step_once();
    assert(world.servo_measurement(2,0,angle,speed));
    assert(std::fabs(angle)<1e-5f && std::fabs(speed)<1e-5f);
    assert(!world.set_servo_input(2,0,0.5f,true,-1));
    assert(world.set_servo_input(2,0,0.5f,true,7.4f));
    world.step_once();
    assert(world.servo_measurement(2,0,angle,speed) && speed>1e-4f);
  }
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
  // A collisionless authored body can have a nonzero centre of mass.
  // Fixing the parent must not create an artificial hinge error in a
  // weightless pose editor. No motor or external load is needed for this test.
  {
    World w;
    kern::physics::WorldSettings ws; ws.gravity={}; ws.enable_sleep=false;
    assert(w.create(ws));
    BodySettings settings; settings.position={1,2,3}; settings.enable_sleep=false;
    const Body parent=w.create_body(settings), child=w.create_body(settings);
    const f32 inertia[6]={0.02f,0.03f,0.04f,0,0,0};
    w.set_mass_data(parent,2,{0.08f,-0.03f,0.04f},inertia);
    w.set_mass_data(child,1,{0.01f,0,0},inertia);
    JointSettings js; js.type=JointType::revolute;
    js.body_a=parent; js.body_b=child;
    const Joint hinge=w.create_joint(js);
    assert(hinge.valid());
    const auto initial=w.pose(child);
    w.set_body_type(parent,BodyType::fixed);
    assert(w.body_type(parent)==BodyType::fixed);
    for (int i=0;i<10;++i) w.step(0.01f,4);
    assert(length(w.pose(child).position-initial.position)<1e-5f);
    assert(length(w.linear_velocity(child))<1e-5f);
    assert(length(w.angular_velocity(child))<1e-5f);
    assert(std::fabs(w.joint_angle(hinge))<1e-5f);
    w.set_body_type(parent,BodyType::dynamic);
    assert(std::fabs(w.mass(parent)-2)<1e-6f);
    for (int i=0;i<10;++i) w.step(0.01f,4);
    assert(length(w.pose(child).position-initial.position)<1e-5f);
    assert(length(w.linear_velocity(child))<1e-5f);
  }
  // A reduced torque limit is a different admissible impulse interval.
  // The previously saturated native motor must respect the new bound
  // immediately, without changing body velocities outside the solve.
  {
    Fixture f(0.01f,10);
    f.world.set_joint_motor(f.joint,true,0,20);
    f.world.step(0.001f,1);
    const f32 before=f.speed();
    assert(std::fabs(before-8)<1e-3f);
    f.world.set_joint_motor(f.joint,true,0,0.1f);
    f.world.step(0.001f,1);
    assert(std::fabs(f.speed()-(before-0.01f))<1e-3f);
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
