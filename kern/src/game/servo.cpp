// Device models (servo.h): profiles as JSON and the position servo's law.
#include "kern/game/servo.h"

#include <cmath>

#include "kern/core/json.h"

namespace kern::game {

namespace {

struct Field { const char* key; f32 ServoProfile::*member; f32 lo, hi; };
constexpr Field kFields[] = {
    {"stiffness", &ServoProfile::stiffness, 0, 1e6f},          {"damping", &ServoProfile::damping, 0, 1e6f},
    {"friction", &ServoProfile::friction, 0, 1e6f},            {"torque", &ServoProfile::torque, 0, 1e6f},
    {"armature", &ServoProfile::armature, 0, 1e3f},            {"delay", &ServoProfile::delay, 0, 1},
    {"spreadStiffness", &ServoProfile::spread_stiffness, 0, 1}, {"spreadDamping", &ServoProfile::spread_damping, 0, 1},
    {"spreadFriction", &ServoProfile::spread_friction, 0, 1},   {"spreadTorque", &ServoProfile::spread_torque, 0, 1},
    {"spreadArmature", &ServoProfile::spread_armature, 0, 1},   {"delayMin", &ServoProfile::delay_min, 0, 1},
    {"delayMax", &ServoProfile::delay_max, 0, 1},
};

}  // namespace

std::string to_json(const ServoProfile& p) {
  json::Value o = json::Value::object();
  o.set("kind", std::string("servo"));
  o.set("name", p.name);
  o.set("model", std::string("voltage-motor-v3"));
  if (!p.source.empty()) o.set("source", p.source);
  for (const Field& f : kFields) o.set(f.key, static_cast<f64>(p.*(f.member)));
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
  const json::Value* model = v.find("model");
  if (!model || !model->is_string() || model->as_string() != "voltage-motor-v3") {
    if (error) *error = "unsupported servo model; recalibrate as voltage-motor-v3";
    return false;
  }
  if (const json::Value* n = v.find("name"); n && n->is_string()) p.name = n->as_string();
  if (const json::Value* s = v.find("source"); s && s->is_string()) p.source = s->as_string();
  for (const Field& f : kFields) {
    const json::Value* x = v.find(f.key);
    if (!x) continue;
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
  if (!valid_servo_loss(p.loss) || p.delay_max < p.delay_min) {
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

f32 bounded_servo_torque(f32 target, f32 q, f32 speed, f32 stiffness, f32 damping, f32 limit) {
  return voltage_motor_torque(target, q, speed, stiffness, damping, limit);
}

f32 servo_step(physics::World& world, physics::Joint joint, physics::Body a, physics::Body b,
                       Vec3 axis_a, f32 target, f32 stiffness, f32 damping, f32 friction, f32 limit,
                       const ServoLoss& loss) {
  if (!world.joint_valid(joint) || !world.body_valid(a) || !world.body_valid(b) || a == b) return 0;
  world.set_joint_spring(joint, 0, 0, 0);

  const f32 axis_length = length(axis_a);
  if (!std::isfinite(axis_length) || !(axis_length > 1e-6f)) return 0;
  const f32 speed = world.joint_speed(joint);
  const f32 tau = bounded_servo_torque(target, world.joint_angle(joint), speed, stiffness, damping, limit);
  const f32 f = motor_friction_budget(loss, friction, tau, world.joint_gravity_torque(joint), speed);
  world.set_joint_motor(joint, f > 0, 0, f);
  if (tau != 0) {
    const Vec3 torque = world.pose(a).rotation.rotate(axis_a / axis_length) * tau;
    if (world.body_type(a) == physics::BodyType::dynamic) world.apply_torque(a, torque * -1.0f);
    if (world.body_type(b) == physics::BodyType::dynamic) world.apply_torque(b, torque);
  }
  return tau;
}

}  // namespace kern::game
