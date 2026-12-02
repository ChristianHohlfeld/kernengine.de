#include "kern/game/level.h"
// Device models (servo.h): profiles as JSON and the position servo's law.
#include "kern/game/servo.h"

#include <cmath>

#include "kern/core/json.h"
#include "kern/game/robot_similarity.h"

namespace kern::game {

namespace {

struct Field { const char* key; f32 ServoProfile::*member; f32 lo, hi; };
constexpr Field kFields[] = {
    {"stiffness", &ServoProfile::stiffness, 0, 1e6f},          {"damping", &ServoProfile::damping, 0, 1e6f},
    {"friction", &ServoProfile::friction, 0, 1e6f},            {"torque", &ServoProfile::torque, 0, 1e6f},
    {"delay", &ServoProfile::delay, 0, 1},
    {"spreadStiffness", &ServoProfile::spread_stiffness, 0, 1}, {"spreadDamping", &ServoProfile::spread_damping, 0, 1},
    {"spreadFriction", &ServoProfile::spread_friction, 0, 1},   {"spreadTorque", &ServoProfile::spread_torque, 0, 1},
    {"spreadArmature", &ServoProfile::spread_armature, 0, 1},   {"delayMin", &ServoProfile::delay_min, 0, 1},
    {"delayMax", &ServoProfile::delay_max, 0, 1},
    {"supplyMin", &ServoProfile::supply_min, 0, 1000}, {"supplyMax", &ServoProfile::supply_max, 0, 1000},
};

}  // namespace

std::string to_json(const ServoProfile& p) {
  json::Value o = json::Value::object();
  o.set("kind", std::string("servo"));
  o.set("name", p.name);
  o.set("model", std::string("bam-motor-v6"));
  if (!p.source.empty()) o.set("source", p.source);
  o.set("armature", p.armature);
  o.set("previousMotorLoad",p.previous_motor_load);
  for (const Field& f : kFields) o.set(f.key, static_cast<f64>(p.*(f.member)));
  for (const auto& f : kServoElectricalFields) o.set(f.name, static_cast<f64>(p.electrical.*(f.member)));
  for (const auto& f : kServoLossFields) o.set(f.name, static_cast<f64>(p.loss.*(f.member)));
  return json::stringify(o, 2) + "\n";
}

bool servo_profile_from_json(std::string_view text, ServoProfile& out, std::string* error) {
  json::Value v;
  if (!json::parse(text, v, error)) return false;
  if (!v.is_object() || (v.has("kind") && v["kind"].as_string() != "servo")) {
    if (error) *error = "not a servo profile";
    return false;
  }
  ServoProfile p;
  if (const auto* v_load=v.find("previousMotorLoad")) {
    if (!v_load->is_bool()) { if (error) *error="invalid previousMotorLoad"; return false; }
    p.previous_motor_load=v_load->as_bool();
  }
  const json::Value* model = v.find("model");
  if (!model || !model->is_string() || model->as_string() != "bam-motor-v6") {
    if (error) *error = "unsupported servo model; recalibrate as bam-motor-v6";
    return false;
  }
  if (const json::Value* n = v.find("name"); n && n->is_string()) p.name = n->as_string();
  if (const json::Value* s = v.find("source"); s && s->is_string()) p.source = s->as_string();
  for (const Field& f : kFields) {
    const json::Value* x = v.find(f.key);
    if (!x) { if (error) *error = std::string("missing ") + f.key; return false; }
    const f64 d = x->as_number(-1);
    if (!x->is_number() || !(d >= f.lo && d <= f.hi)) {
      if (error) *error = std::string("bad value for ") + f.key;
      return false;
    }
    p.*(f.member) = static_cast<f32>(d);
  }
  for (const auto& f : kServoLossFields) {
    const json::Value* x = v.find(f.name);
    if (!x || !x->is_number() || !(x->as_number(-1) >= 0 && x->as_number(-1) <= 1e9)) {
      if (error) *error = std::string("missing or bad value for ") + f.name;
      return false;
    }
    p.loss.*(f.member) = static_cast<f32>(x->as_number());
  }
  for (const auto& f : kServoElectricalFields) {
    const json::Value* x=v.find(f.name);
    // Older v6 profiles used the nominal stall torque as the effort cap.
    if (!x && f.member==&ServoElectrical::effort_limit_voltage) continue;
    if (!x || !x->is_number() || !(x->as_number() >= f.lo && x->as_number() <= f.hi)) {
      if (error) *error = std::string("missing or invalid ") + f.name;
      return false;
    }
    p.electrical.*(f.member)=static_cast<f32>(x->as_number());
  }
  const json::Value* ar=v.find("armature");
  if (!ar || !ar->is_number() || !(ar->as_number() >= 0 && ar->as_number() <= 1e3)) {
    if (error) *error = "missing or invalid armature";
    return false;
  }
  p.armature=ar->as_number();
  if (!valid_servo_electrical(p.electrical) || !valid_servo_loss(p.loss) || p.delay_max < p.delay_min || p.supply_max < p.supply_min) {
    if (error) *error = "invalid motor loss or delay range";
    return false;
  }
  if (p.stiffness <= 0 || p.torque <= 0) {
    if (error) *error = "stiffness and torque must be positive";
    return false;
  }
  out = std::move(p);
  return true;
}

bool apply_servo_profile(JointComponent& j,const ServoProfile& p) {
  if (!j.servo || j.kind!=JointKind::hinge) return false;
  const RobotSimilarity units(j.servo_scale);
  if (!units.valid()) return false;
  j.reflected_armature=p.armature*units.inertia;
  j.servo_electrical=p.electrical;
  j.servo_command_delay=p.delay;
  j.servo_previous_motor_load=p.previous_motor_load;
  j.servo_stiffness=p.stiffness*units.torque;
  j.servo_damping=p.damping*units.angular_damping;
  j.servo_friction=p.friction*units.torque;
  j.servo_loss=scale_servo_loss(p.loss,units.torque,units.time);
  j.max_motor_force=p.torque*units.torque;
  return true;
}

f32 bounded_servo_torque(f32 target, f32 q, f32 speed, f32 stiffness, f32 damping, f32 limit) {
  return voltage_motor_torque(target, q, speed, stiffness, damping, limit);
}

f32 servo_step(physics::World& world, physics::Joint joint, physics::Body a, physics::Body b,
               Vec3 axis_a, f32 target, const ServoActuatorConfig& c, ServoState& state,
               f32 world_dt, f64 bus_voltage, Span<const physics::Body> subtree,
               f32 contact_dt, bool enabled,const ServoRotorDrive* drive) {
  if (!world.revolute_connects(joint,a,b)) {
    state.electrical={}; return 0;
  }
  const RobotSimilarity units(c.scale);
  if (!units.valid()) { state.electrical={}; return 0; }
  const f32 axis_length = length(axis_a);
  if (!std::isfinite(axis_length) || !(axis_length > 1e-6f)) { state.electrical={}; return 0; }
  world.set_joint_spring(joint,0,0,0);
  const f32 speed=world.joint_speed(joint)*units.time;
  physics::Body motor_a=a,motor_b=b;
  Vec3 motor_axis=axis_a/axis_length;
  f64 ratio=1, electrical_speed=speed;
  bool rotor_bearing_valid=false;
  if (drive) {
    ratio=drive->ratio;
    const f32 n=length(drive->axis_housing);
    rotor_bearing_valid=drive->housing==a && drive->rotor!=b &&
                        world.revolute_connects(drive->joint,drive->housing,drive->rotor);
    const bool valid=rotor_bearing_valid&&
                     std::isfinite(ratio)&&std::fabs(ratio)>=1e-6&&std::fabs(ratio)<=1e6&&std::isfinite(n)&&n>1e-6f;
    if (!valid) enabled=false;
    else {
      motor_a=drive->housing; motor_b=drive->rotor; motor_axis=drive->axis_housing/n;
      electrical_speed=world.joint_speed(drive->joint)*units.time/ratio;
    }
  }
  const f64 previous_torque=state.electrical.torque;
  if (!enabled) state=ServoState{};
  const auto motor=enabled ? step_motor_at_speed(state,c.electrical,target,world.joint_angle(joint),speed,electrical_speed,
                              c.stiffness/units.torque,c.damping/units.angular_damping,c.torque/units.torque,
                              c.delay,world_dt/units.time,bus_voltage) : MotorElectricalSample{};
  const ServoLoss real_loss=scale_servo_loss(c.loss,1/units.torque,1/units.time);
  // Pinned BAM mujoco.py and mjlab.py read qfrc_actuator from the prior
  // solve, along with prior constraint forces. Preserve that sampling
  // convention for profiles fitted/trained with that backend. Other
  // identified models can use the contemporaneous constitutive sample.
  const f64 load_torque=c.previous_motor_load?previous_torque:motor.torque;
  const f32 f=motor_friction_budget(real_loss,c.friction/units.torque,static_cast<f32>(load_torque),
                   world.joint_external_torque(joint,subtree,contact_dt,
                     drive?drive->output_mesh_peer:physics::Body{})/units.torque,speed)*units.torque;
  // Split the voltage source and its electrical loss. The previous explicit
  // net torque could reverse a light shaft solely through over-integration
  // of back-EMF. Here the stock solver resolves the *measured-law* passive
  // budget; no artificial friction, inertia, post-step correction or spring.
  const f32 brake=enabled ? static_cast<f32>(motor.brake_torque*units.torque/std::fabs(ratio)) : 0;
  if (drive) {
    // The electrical brake belongs on the actual rotor, not the output.
    // The output's mechanical gearbox loss remains its own torque bound.
    world.set_joint_motor(joint,f>0,0,f);
    if (rotor_bearing_valid)
      world.set_joint_motor(drive->joint,enabled && brake>0,0,enabled?brake:0);
  } else {
    // One native hinge motor can resolve the sum of two opposing passive
    // budgets. Both are sampled at the beginning of this solver slice.
    const f32 passive=f+brake;
    world.set_joint_motor(joint,passive>0,0,passive);
  }
  const f32 tau=static_cast<f32>(motor.torque*units.torque); // constitutive sample, not the solved impulse
  if (motor.drive_torque!=0 && enabled) {
    // Power-conjugate coordinate transformation: T_rotor=T_ref/N,
    // omega_ref=omega_rotor/N. Teeth, not code, transmit output torque.
    const Vec3 torque=world.pose(motor_a).rotation.rotate(motor_axis)*static_cast<f32>(motor.drive_torque*units.torque/ratio);
    if (world.body_type(motor_a)==physics::BodyType::dynamic) world.apply_torque(motor_a,torque*-1.0f);
    if (world.body_type(motor_b)==physics::BodyType::dynamic) world.apply_torque(motor_b,torque);
  }
  return tau;
}

f32 servo_step(physics::World& world, physics::Joint joint, physics::Body a, physics::Body b,
               Vec3 axis_a, f32 target, f32 stiffness, f32 damping, f32 friction, f32 limit,
               const ServoLoss& loss) {
  ServoActuatorConfig c; c.stiffness=stiffness; c.damping=damping; c.friction=friction; c.torque=limit; c.loss=loss;
  ServoState state;
  return servo_step(world,joint,a,b,axis_a,target,c,state,0.005f,c.electrical.supply_voltage);
}

} // namespace kern::game
