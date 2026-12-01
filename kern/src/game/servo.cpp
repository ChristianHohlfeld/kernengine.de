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
  o.set("model", std::string("bounded-pd-v1"));
  if (!p.source.empty()) o.set("source", p.source);
  for (const Field& f : kFields) o.set(f.key, static_cast<f64>(p.*(f.member)));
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
  if (!model || !model->is_string() || model->as_string() != "bounded-pd-v1") {
    if (error) *error = "unsupported servo model; recalibrate old spring profiles as bounded-pd-v1";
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
  if (p.stiffness <= 0 || p.torque <= 0) {
    if (error) *error = "stiffness and torque must be positive";
    return false;
  }
  if (p.delay_max < p.delay_min) p.delay_max = p.delay_min;
  out = std::move(p);
  return true;
}

f32 bounded_servo_torque(f32 target, f32 q, f32 speed, f32 stiffness, f32 damping, f32 limit) {
  if (!std::isfinite(target) || !std::isfinite(q) || !std::isfinite(speed) ||
      !std::isfinite(stiffness) || !std::isfinite(damping) || !std::isfinite(limit) ||
      stiffness < 0 || damping < 0 || !(limit > 0)) return 0;
  // Evaluate in double so even finite extreme inputs cannot overflow a float
  // before saturation. Both motoring and braking are limited.
  const f64 tau = static_cast<f64>(stiffness) * (static_cast<f64>(target) - q)
                - static_cast<f64>(damping) * speed;
  return static_cast<f32>(clamp(tau, -static_cast<f64>(limit), static_cast<f64>(limit)));
}

f32 servo_step(physics::World& world, physics::Joint joint, physics::Body a, physics::Body b,
                       Vec3 axis_a, f32 target, f32 stiffness, f32 damping, f32 friction, f32 limit) {
  if (!world.joint_valid(joint) || !world.body_valid(a) || !world.body_valid(b) || a == b) return 0;
  world.set_joint_spring(joint, 0, 0, 0);
  const f32 f = std::isfinite(friction) ? max_of(0.0f, friction) : 0.0f;
  world.set_joint_motor(joint, f > 0, 0, f);
  const f32 axis_length = length(axis_a);
  if (!std::isfinite(axis_length) || !(axis_length > 1e-6f)) return 0;
  const f32 tau = bounded_servo_torque(target, world.joint_angle(joint), world.joint_speed(joint),
                                       stiffness, damping, limit);
  if (tau != 0) {
    const Vec3 torque = world.pose(a).rotation.rotate(axis_a / axis_length) * tau;
    if (world.body_type(a) == physics::BodyType::dynamic) world.apply_torque(a, torque * -1.0f);
    if (world.body_type(b) == physics::BodyType::dynamic) world.apply_torque(b, torque);
  }
  return tau;
}

}  // namespace kern::game
