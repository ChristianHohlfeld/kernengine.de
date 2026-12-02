#include <unordered_map>
#include "kern/game/level.h"
#include "kern/physics/mass_properties.h"
#include "kern/game/project.h"
#include "kern/core/dmath.h"

#include "kern/audio/synth.h"
#include "kern/logic/engine_libraries.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <unordered_set>

namespace kern::game {

namespace {

constexpr f32 kDeg = kPi / 180.0f;

template <typename E, std::size_t N>
bool parse_enum(std::string_view s, const char* const (&names)[N], E& out) {
  for (std::size_t i = 0; i < N; ++i)
    if (s == names[i]) { out = static_cast<E>(i); return true; }
  return false;
}

constexpr const char* kShapeNames[] = {"box", "sphere", "cylinder", "cone", "capsule", "plane", "torus", "ramp", "mesh"};
constexpr const char* kMotionNames[] = {"static", "kinematic", "dynamic"};
constexpr const char* kColliderNames[] = {"auto", "box", "sphere", "capsule", "hull"};
constexpr const char* kJointNames[] = {"hinge", "slider", "ball", "fixed", "distance", "wheel", "motor", "parallel", "noCollision"};
constexpr const char* kControlNames[] = {"hovercar", "rolling", "character", "flyer", "vehicle", "soldier", "walker"};
constexpr const char* kWeaponNames[] = {"rifle", "pistol", "shotgun", "sniper"};
constexpr const char* kCameraNames[] = {"chase", "firstPerson", "topDown"};
constexpr const char* kTriggerNames[] = {"goal", "hazard", "checkpoint", "message", "launch", "teleport", "damage", "event"};
constexpr const char* kMoverNames[] = {"sine", "pingPong", "loop"};
constexpr const char* kGoalNames[] = {"none", "collectAll", "reachGoal", "survive", "score"};

// ---- writing ----

json::Value vec(Vec3 v) {
  json::Value a = json::Value::array();
  for (int i = 0; i < 3; ++i) {
    // Short decimal output: 1e-6 precision is plenty for an editor document.
    const f64 x = std::round(static_cast<f64>(v[i]) * 1e6) / 1e6;
    a.push(x == 0 ? 0.0 : x);
  }
  return a;
}
json::Value num(f32 v) {
  const f64 x = std::round(static_cast<f64>(v) * 1e6) / 1e6;
  return x == 0 ? 0.0 : x;
}
/// Seven significant digits (inertia tensors span many orders of magnitude).
json::Value sig(f32 v) {
  char b[32];
  std::snprintf(b, sizeof b, "%.7g", static_cast<f64>(v));
  return std::strtod(b, nullptr);
}

// ---- reading ----

struct Reader {
  const json::Value& v;
  std::string* error;
  const char* where = nullptr;   // what it reads ("world", "controller" ...): the start of every message it gives
  bool ok = true;
  std::vector<std::string_view> keys = {};   // every key it read or knows, in that order (done: no other may stand there)

  bool fail(const std::string& what) {
    if (ok && error) *error = where ? std::string(where) + "." + what : what;
    ok = false;
    return false;
  }
  /// The member `key` (null: none) - a key of this object.
  const json::Value* find(const char* key) {
    known(key);
    return v.find(key);
  }
  /// A key of this object that it reads by other means (a nested object, a list).
  void known(std::string_view key) {
    for (std::string_view k : keys)
      if (k == key) return;
    keys.push_back(key);
  }
  /// The end of the object: false when it failed, or a member is none of its keys (kern/docs/app.md 2.: the message
  /// names the key and the keys there are).
  bool done() {
    if (!ok) return false;
    if (const std::string e = json::unknown_key(v, keys); !e.empty()) return fail(e);
    return true;
  }
  void number(const char* key, f32& out, f64 lo = -1e9, f64 hi = 1e9) {
    const json::Value* x = find(key);
    if (!x) return;
    if (!x->is_number() || !std::isfinite(x->as_number())) { fail(std::string(key) + " must be a number"); return; }
    out = static_cast<f32>(std::clamp(x->as_number(), lo, hi));
  }
  void integer(const char* key, i32& out, i32 lo, i32 hi) {
    f32 f = static_cast<f32>(out);
    number(key, f, lo, hi);
    out = static_cast<i32>(std::lround(f));
  }
  void uinteger(const char* key, u32& out) {
    const json::Value* x = find(key);
    if (!x) return;
    if (!x->is_number() || x->as_number() < 0 || x->as_number() > 4294967295.0) { fail(std::string(key) + " must be an unsigned integer"); return; }
    out = static_cast<u32>(x->as_number());
  }
  void boolean(const char* key, bool& out) {
    const json::Value* x = find(key);
    if (!x) return;
    if (!x->is_bool()) { fail(std::string(key) + " must be true or false"); return; }
    out = x->as_bool();
  }
  void string(const char* key, std::string& out) {
    const json::Value* x = find(key);
    if (!x) return;
    if (!x->is_string()) { fail(std::string(key) + " must be a string"); return; }
    out = x->as_string();
  }
  void vector(const char* key, Vec3& out) {
    const json::Value* x = find(key);
    if (!x) return;
    if (!x->is_array() || x->size() != 3) { fail(std::string(key) + " must be [x, y, z]"); return; }
    for (int i = 0; i < 3; ++i) {
      const json::Value& c = (*x)[static_cast<std::size_t>(i)];
      if (!c.is_number() || !std::isfinite(c.as_number()) || std::fabs(c.as_number()) > 1e7) { fail(std::string(key) + " has an invalid component"); return; }
      out[i] = static_cast<f32>(c.as_number());
    }
  }
  template <std::size_t N>
  void numbers(const char* key, f32 (&out)[N], f64 lo, f64 hi) {
    const json::Value* x = find(key);
    if (!x) return;
    if (!x->is_array() || x->size() != N) { fail(std::string(key) + " must be an array of " + std::to_string(N) + " numbers"); return; }
    for (std::size_t i = 0; i < N; ++i) {
      const json::Value& c = (*x)[i];
      if (!c.is_number() || !std::isfinite(c.as_number()) || c.as_number() < lo || c.as_number() > hi) { fail(std::string(key) + " has an invalid component"); return; }
      out[i] = static_cast<f32>(c.as_number());
    }
  }
  void color(const char* key, Vec3& out) {
    const json::Value* x = find(key);
    if (!x) return;
    if (!x->is_string() || !parse_hex_color(x->as_string(), out)) fail(std::string(key) + " must be a #rrggbb colour");
  }
  template <typename E, std::size_t N>
  void enumeration(const char* key, const char* const (&names)[N], E& out) {
    const json::Value* x = find(key);
    if (!x) return;
    if (!x->is_string() || !parse_enum(x->as_string(), names, out)) {
      // (which value, and the ones there are)
      std::string known;
      for (const char* n : names) known += (known.empty() ? "" : ", ") + std::string(n);
      fail(std::string(key) + ": unknown value " + (x->is_string() ? "\"" + x->as_string() + "\"" : std::string("(not a text)")) + " - one of " + known);
    }
  }
  void flags(const char* key, bool (&out)[3]) {
    const json::Value* x = find(key);
    if (!x) return;
    if (!x->is_array() || x->size() != 3) { fail(std::string(key) + " must be [x, y, z] booleans"); return; }
    for (int i = 0; i < 3; ++i) out[i] = (*x)[static_cast<std::size_t>(i)].truthy();
  }
};

json::Value transform_json(const Transform& t) {
  json::Value o = json::Value::object();
  o.set("position", vec(t.position));
  o.set("rotation", vec(t.rotation));
  o.set("scale", vec(t.scale));
  return o;
}

json::Value material_json(const MaterialDesc& m) {
  json::Value o = json::Value::object();
  o.set("color", hex_color(m.color));
  o.set("roughness", num(m.roughness));
  o.set("metalness", num(m.metalness));
  o.set("emissive", hex_color(m.emissive));
  o.set("emissiveStrength", num(m.emissive_strength));
  o.set("opacity", num(m.opacity));
  o.set("unlit", m.unlit);
  o.set("castShadow", m.cast_shadow);
  o.set("doubleSided", m.double_sided);
  o.set("texture", m.texture);
  o.set("tiling", num(m.tiling));
  return o;
}

bool read_material(const json::Value& v, MaterialDesc& m, std::string* error) {
  if (!v.is_object()) return true;
  Reader r{v, error};
  r.color("color", m.color);
  r.number("roughness", m.roughness, 0, 1);
  r.number("metalness", m.metalness, 0, 1);
  r.color("emissive", m.emissive);
  r.number("emissiveStrength", m.emissive_strength, 0, 1000);
  r.number("opacity", m.opacity, 0, 1);
  r.boolean("unlit", m.unlit);
  r.boolean("castShadow", m.cast_shadow);
  r.boolean("doubleSided", m.double_sided);
  r.string("texture", m.texture);
  r.number("tiling", m.tiling, 0.001, 1000);
  return r.done();
}

}  // namespace

// ---------------------------------------------------------------------------
// names

const char* shape_name(Shape s) { return kShapeNames[static_cast<u32>(s)]; }
bool parse_shape(std::string_view s, Shape& out) { return parse_enum(s, kShapeNames, out); }
const char* motion_name(Motion m) { return kMotionNames[static_cast<u32>(m)]; }
const char* collider_shape_name(ColliderShape s) { return kColliderNames[static_cast<u32>(s)]; }
const char* joint_kind_name(JointKind k) { return kJointNames[static_cast<u32>(k)]; }
const char* control_mode_name(ControlMode m) { return kControlNames[static_cast<u32>(m)]; }
const char* camera_mode_name(CameraMode m) { return kCameraNames[static_cast<u32>(m)]; }
const char* weapon_kind_name(WeaponKind k) { return kWeaponNames[static_cast<u32>(k)]; }
const char* trigger_action_name(TriggerAction a) { return kTriggerNames[static_cast<u32>(a)]; }
const char* mover_mode_name(MoverMode m) { return kMoverNames[static_cast<u32>(m)]; }
const char* game_goal_name(GameGoal g) { return kGoalNames[static_cast<u32>(g)]; }

// ---------------------------------------------------------------------------
// transforms

Quat euler_to_quat(Vec3 d) {
  const Quat qx = Quat::axis_angle({1, 0, 0}, d.x * kDeg);
  const Quat qy = Quat::axis_angle({0, 1, 0}, d.y * kDeg);
  const Quat qz = Quat::axis_angle({0, 0, 1}, d.z * kDeg);
  return qz * qy * qx;
}

WeaponComponent weapon_preset(WeaponKind kind) {
  WeaponComponent w;
  w.kind = kind;
  switch (kind) {
    case WeaponKind::rifle: break;  // the defaults: 24 dmg, 600 rpm automatic, 30 / 120
    case WeaponKind::pistol:
      w.damage = 30; w.fire_rate = 360; w.automatic = false; w.magazine = 12; w.reserve = 60; w.reload_time = 1.4f;
      w.spread = 1.0f; w.aim_spread = 0.25f; w.recoil = 1.1f; w.range = 120; w.headshot = 2.0f; w.aim_fov = 52;
      w.fire_sound = "builtin:pistol";
      break;
    case WeaponKind::shotgun:
      w.damage = 11; w.pellets = 8; w.fire_rate = 75; w.automatic = false; w.magazine = 6; w.reserve = 36; w.reload_time = 2.6f;
      w.spread = 4.5f; w.aim_spread = 3.2f; w.recoil = 2.4f; w.range = 45; w.headshot = 1.5f; w.impulse = 2; w.aim_fov = 55;
      w.fire_sound = "builtin:launcher";
      break;
    case WeaponKind::sniper:
      w.damage = 90; w.fire_rate = 45; w.automatic = false; w.magazine = 5; w.reserve = 25; w.reload_time = 2.8f;
      w.spread = 3.0f; w.aim_spread = 0.02f; w.recoil = 3.0f; w.range = 1000; w.headshot = 3.0f; w.impulse = 12; w.aim_fov = 16;
      w.fire_sound = "builtin:sniper";
      break;
  }
  return w;
}

Vec3 quat_to_euler(Quat q) {
  const f32 n = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
  if (n > 0) { q.x /= n; q.y /= n; q.z /= n; q.w /= n; }
  // ZYX (yaw, pitch, roll) decomposition.
  const f32 sinp = clamp(2 * (q.w * q.y - q.z * q.x), -1.0f, 1.0f);
  const f32 pitch = kern::dm::asin(sinp);
  f32 roll, yaw;
  if (std::fabs(sinp) > 0.99999f) {
    // Gimbal lock: put everything into yaw.
    roll = 0;
    yaw = kern::dm::atan2(-2 * (q.x * q.y - q.w * q.z), 1 - 2 * (q.x * q.x + q.z * q.z));
  } else {
    roll = kern::dm::atan2(2 * (q.w * q.x + q.y * q.z), 1 - 2 * (q.x * q.x + q.y * q.y));
    yaw = kern::dm::atan2(2 * (q.w * q.z + q.x * q.y), 1 - 2 * (q.y * q.y + q.z * q.z));
  }
  auto tidy = [](f32 deg) {
    const f32 r = std::round(deg * 1e4f) / 1e4f;
    return r == 0 ? 0.0f : r;  // no negative zero in the details panel
  };
  return {tidy(roll / kDeg), tidy(pitch / kDeg), tidy(yaw / kDeg)};
}

Mat4 transform_matrix(const Transform& t) { return Mat4::trs(t.position, euler_to_quat(t.rotation), t.scale); }

Transform matrix_transform(const Mat4& m) {
  Transform t;
  t.position = m.translation();
  Vec3 c0{m.m[0], m.m[1], m.m[2]}, c1{m.m[4], m.m[5], m.m[6]}, c2{m.m[8], m.m[9], m.m[10]};
  t.scale = {length(c0), length(c1), length(c2)};
  if (t.scale.x > 1e-9f) c0 = c0 / t.scale.x;
  if (t.scale.y > 1e-9f) c1 = c1 / t.scale.y;
  if (t.scale.z > 1e-9f) c2 = c2 / t.scale.z;
  // Rotation matrix -> quaternion.
  const f32 trace = c0.x + c1.y + c2.z;
  Quat q;
  if (trace > 0) {
    const f32 s = std::sqrt(trace + 1) * 2;
    q = {(c1.z - c2.y) / s, (c2.x - c0.z) / s, (c0.y - c1.x) / s, 0.25f * s};
  } else if (c0.x > c1.y && c0.x > c2.z) {
    const f32 s = std::sqrt(1 + c0.x - c1.y - c2.z) * 2;
    q = {0.25f * s, (c1.x + c0.y) / s, (c2.x + c0.z) / s, (c1.z - c2.y) / s};
  } else if (c1.y > c2.z) {
    const f32 s = std::sqrt(1 + c1.y - c0.x - c2.z) * 2;
    q = {(c1.x + c0.y) / s, 0.25f * s, (c2.y + c1.z) / s, (c2.x - c0.z) / s};
  } else {
    const f32 s = std::sqrt(1 + c2.z - c0.x - c1.y) * 2;
    q = {(c2.x + c0.z) / s, (c2.y + c1.z) / s, 0.25f * s, (c0.y - c1.x) / s};
  }
  t.rotation = quat_to_euler(q);
  return t;
}

// ---------------------------------------------------------------------------
// level

Actor* Level::find(ActorId id) {
  if (!id) return nullptr;
  for (Actor& a : actors)
    if (a.id == id) return &a;
  return nullptr;
}
const Actor* Level::find(ActorId id) const { return const_cast<Level*>(this)->find(id); }

Actor& Level::add(Actor actor) {
  if (!actor.id || find(actor.id)) actor.id = next_id;
  next_id = max_of(next_id, actor.id + 1);
  actors.push_back(std::move(actor));
  return actors.back();
}

std::vector<ActorId> Level::children(ActorId parent) const {
  std::vector<ActorId> out;
  for (const Actor& a : actors)
    if (a.parent == parent) out.push_back(a.id);
  return out;
}

Mat4 Level::world_matrix(ActorId id) const {
  Mat4 m;
  u32 guard = 0;
  for (const Actor* a = find(id); a && guard < 256; a = find(a->parent), ++guard) m = transform_matrix(a->transform) * m;
  return m;
}

ActorId Level::body_owner(ActorId id) const {
  u32 guard = 0;
  for (const Actor* a = find(id); a && guard < 256; a = find(a->parent), ++guard)
    if (a->body) return a->id;
  return 0;
}

bool Level::is_ancestor(ActorId ancestor, ActorId id) const {
  u32 guard = 0;
  for (const Actor* a = find(id); a && guard < 256; ++guard) {
    if (a->parent == ancestor && ancestor) return true;
    a = find(a->parent);
  }
  return false;
}

const TextureAsset* Level::texture(std::string_view id) const {
  for (const TextureAsset& t : textures)
    if (t.id == id) return &t;
  return nullptr;
}

const SoundAsset* Level::sound(std::string_view id) const {
  for (const SoundAsset& s : sounds)
    if (s.id == id) return &s;
  return nullptr;
}

const MotionAsset* Level::motion(std::string_view name) const {
  for (const MotionAsset& m : motions)
    if (m.name == name) return &m;
  return nullptr;
}

MotionAsset* Level::motion(std::string_view name) {
  for (MotionAsset& m : motions)
    if (m.name == name) return &m;
  return nullptr;
}

bool motion_name_ok(std::string_view name) {
  if (name.empty() || name.size() > 38) return false;
  for (char c : name)
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
  return true;
}

// ---------------------------------------------------------------------------
// colours

std::string hex_color(Vec3 c) {
  char buf[8];
  auto b = [](f32 v) { return static_cast<int>(std::lround(clamp(v, 0.0f, 1.0f) * 255)); };
  std::snprintf(buf, sizeof buf, "#%02x%02x%02x", b(c.x), b(c.y), b(c.z));
  return buf;
}

bool parse_hex_color(std::string_view s, Vec3& out) {
  if (s.size() != 7 || s[0] != '#') return false;
  u32 v = 0;
  for (std::size_t i = 1; i < 7; ++i) {
    const char c = s[i];
    const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
    if (d < 0) return false;
    v = v * 16 + static_cast<u32>(d);
  }
  out = kern::hex_color(v);
  return true;
}

Vec3 srgb_to_linear(Vec3 c) {
  auto f = [](f32 v) { return v <= 0.04045f ? v / 12.92f : kern::dm::pow((v + 0.055f) / 1.055f, 2.4f); };
  return {f(c.x), f(c.y), f(c.z)};
}

// ---------------------------------------------------------------------------
// actors

json::Value actor_to_json(const Actor& a) {
  json::Value o = json::Value::object();
  o.set("id", a.id);
  o.set("name", a.name);
  if (a.parent) o.set("parent", a.parent);
  if (!a.folder.empty()) o.set("folder", a.folder);
  if (a.hidden) o.set("hidden", true);
  if (a.locked) o.set("locked", true);
  if (a.is_template) o.set("template", true);
  o.set("transform", transform_json(a.transform));
  if (!a.tags.empty()) {
    json::Value t = json::Value::array();
    for (const std::string& s : a.tags) t.push(s);
    o.set("tags", std::move(t));
  }
  json::Value c = json::Value::object();
  if (a.mesh) {
    const MeshComponent& m = *a.mesh;
    json::Value x = json::Value::object();
    x.set("shape", shape_name(m.shape));
    x.set("size", vec(m.size));
    x.set("radius", num(m.radius));
    x.set("height", num(m.height));
    x.set("segments", m.segments);
    if (!m.asset.empty()) x.set("asset", m.asset);
    x.set("collision", m.collision);
    x.set("friction", num(m.friction));
    x.set("restitution", num(m.restitution));
    x.set("rollingResistance", num(m.rolling_resistance));
    if (!m.surface.empty()) x.set("surface", m.surface);
    x.set("material", material_json(m.material));
    c.set("mesh", std::move(x));
  }
  if (a.light) {
    json::Value x = json::Value::object();
    x.set("color", hex_color(a.light->color));
    x.set("intensity", num(a.light->intensity));
    x.set("range", num(a.light->range));
    c.set("light", std::move(x));
  }
  if (a.body) {
    const BodyComponent& b = *a.body;
    json::Value x = json::Value::object();
    x.set("motion", motion_name(b.motion));
    x.set("mass", num(b.mass));
    x.set("linearDamping", num(b.linear_damping));
    x.set("angularDamping", num(b.angular_damping));
    x.set("gravityScale", num(b.gravity_scale));
    x.set("bullet", b.bullet);
    x.set("startAwake", b.start_awake);
    x.set("allowSleep", b.allow_sleep);
    json::Value ll = json::Value::array(), la = json::Value::array();
    for (int i = 0; i < 3; ++i) { ll.push(b.lock_linear[i]); la.push(b.lock_angular[i]); }
    x.set("lockLinear", std::move(ll));
    x.set("lockAngular", std::move(la));
    x.set("linearVelocity", vec(b.linear_velocity));
    x.set("angularVelocity", vec(b.angular_velocity));
    x.set("impactSound", b.impact_sound);
    x.set("impactThreshold", num(b.impact_threshold));
    if (b.explicit_inertia()) {
      x.set("centerOfMass", vec(b.center_of_mass));
      json::Value in = json::Value::array();
      for (f32 v : b.inertia) in.push(sig(v));
      x.set("inertia", std::move(in));
    }
    c.set("body", std::move(x));
  }
  if (!a.colliders.empty()) {
    json::Value list = json::Value::array();
    for (const ColliderComponent& k : a.colliders) {
      json::Value x = json::Value::object();
      x.set("shape", collider_shape_name(k.shape));
      x.set("center", vec(k.center));
      x.set("rotation", vec(k.rotation));
      x.set("size", vec(k.size));
      x.set("radius", num(k.radius));
      x.set("length", num(k.length));
      if (!k.points.empty()) {
        json::Value pts = json::Value::array();
        for (const Vec3& p : k.points) pts.push(vec(p));
        x.set("points", std::move(pts));
      }
      x.set("density", num(k.density));
      x.set("friction", num(k.friction));
      x.set("restitution", num(k.restitution));
      x.set("rollingResistance", num(k.rolling_resistance));
      if (!k.surface.empty()) x.set("surface", k.surface);
      x.set("sensor", k.sensor);
      x.set("category", k.category);
      x.set("mask", k.mask);
      x.set("group", k.group);
      if (k.impact_sound != "auto") x.set("impactSound", k.impact_sound);
      list.push(std::move(x));
    }
    c.set("colliders", std::move(list));
  }
  if (!a.joints.empty()) {
    json::Value list = json::Value::array();
    for (const JointComponent& j : a.joints) {
      json::Value x = json::Value::object();
      x.set("kind", joint_kind_name(j.kind));
      x.set("target", j.target);
      x.set("anchor", vec(j.anchor));
      x.set("axis", vec(j.axis));
      x.set("collideConnected", j.collide_connected);
      x.set("enableLimit", j.enable_limit);
      x.set("lower", num(j.lower));
      x.set("upper", num(j.upper));
      if (j.reference != 0) x.set("reference", num(j.reference));
      x.set("enableMotor", j.enable_motor);
      x.set("motorSpeed", num(j.motor_speed));
      x.set("maxMotorForce", num(j.max_motor_force));
      x.set("enableSpring", j.enable_spring);
      x.set("springHertz", num(j.spring_hertz));
      x.set("springDamping", num(j.spring_damping));
      x.set("length", num(j.length));
      x.set("breakForce", num(j.break_force));
      x.set("breakTorque", num(j.break_torque));
      x.set("breakSound", j.break_sound);
      if (j.reflected_armature != 0) x.set("reflectedArmature", j.reflected_armature);
      if (!j.gear_train.empty()) {
        json::Value train=json::Value::array();
        for (const GearStage& g:j.gear_train) {
          json::Value stage=json::Value::object();
          stage.set("shaft",g.shaft); stage.set("pinionTeeth",g.pinion_teeth); stage.set("wheelTeeth",g.wheel_teeth);
          stage.set("internal",g.internal_mesh);
          train.push(std::move(stage));
        }
        x.set("gearTrain",std::move(train));
      }
      if (j.servo) {
        x.set("servo", true);
        x.set("servoTarget", num(j.servo_target));
        x.set("servoStiffness", num(j.servo_stiffness));
        x.set("servoDamping", num(j.servo_damping));
        x.set("servoFriction", num(j.servo_friction));
        for (const auto& f : kServoLossFields)
          x.set(std::string("servoLoss_") + f.name, num(j.servo_loss.*(f.member)));
        for (const auto& f : kServoElectricalFields) x.set(f.level_key, num(j.servo_electrical.*(f.member)));
        x.set("servoScale",num(j.servo_scale));
        x.set("servoCommandDelay",num(j.servo_command_delay));
        x.set("servoPreviousMotorLoad",j.servo_previous_motor_load);
      }
      list.push(std::move(x));
    }
    c.set("joints", std::move(list));
  }
  if (a.controller) {
    const ControllerComponent& k = *a.controller;
    json::Value x = json::Value::object();
    x.set("mode", control_mode_name(k.mode));
    if (k.mode == ControlMode::walker) {
      x.set("autonomous", k.autonomous);
      x.set("gait", k.gait);
      x.set("actions", k.actions);
      if (k.kern_extras) x.set("kernExtras", true);
      if (k.rollers) x.set("rollers", true);
      if (k.servo_delay != 0.02f) x.set("servoDelay", num(k.servo_delay));
    }
    x.set("maxSpeed", num(k.max_speed));
    x.set("acceleration", num(k.acceleration));
    x.set("turnRate", num(k.turn_rate));
    x.set("jumpSpeed", num(k.jump_speed));
    x.set("boost", k.boost);
    x.set("boostSpeed", num(k.boost_speed));
    x.set("hoverHeight", num(k.hover_height));
    x.set("camera", camera_mode_name(k.camera));
    x.set("cameraDistance", num(k.camera_distance));
    x.set("cameraHeight", num(k.camera_height));
    x.set("cameraFov", num(k.camera_fov));
    x.set("engineSound", k.engine_sound);
    x.set("jumpSound", k.jump_sound);
    x.set("boostSound", k.boost_sound);
    x.set("crouchSpeed", num(k.crouch_speed));
    x.set("eyeHeight", num(k.eye_height));
    x.set("lookSensitivity", num(k.look_sensitivity));
    x.set("headBob", k.head_bob);
    c.set("controller", std::move(x));
  }
  if (a.weapon) {
    const WeaponComponent& k = *a.weapon;
    json::Value x = json::Value::object();
    x.set("kind", weapon_kind_name(k.kind));
    x.set("damage", num(k.damage));
    x.set("fireRate", num(k.fire_rate));
    x.set("automatic", k.automatic);
    x.set("magazine", k.magazine);
    x.set("reserve", k.reserve);
    x.set("reloadTime", num(k.reload_time));
    x.set("spread", num(k.spread));
    x.set("aimSpread", num(k.aim_spread));
    x.set("recoil", num(k.recoil));
    x.set("range", num(k.range));
    x.set("headshot", num(k.headshot));
    x.set("impulse", num(k.impulse));
    x.set("pellets", k.pellets);
    x.set("aimFov", num(k.aim_fov));
    x.set("fireSound", k.fire_sound);
    x.set("reloadSound", k.reload_sound);
    c.set("weapon", std::move(x));
  }
  if (a.health) {
    const HealthComponent& k = *a.health;
    json::Value x = json::Value::object();
    x.set("maxHealth", num(k.max_health));
    x.set("armor", num(k.armor));
    x.set("regenDelay", num(k.regen_delay));
    x.set("regenRate", num(k.regen_rate));
    x.set("respawn", k.respawn);
    x.set("respawnDelay", num(k.respawn_delay));
    x.set("points", num(k.points));
    x.set("hitSound", k.hit_sound);
    x.set("deathSound", k.death_sound);
    x.set("explodeRadius", num(k.explode_radius));
    x.set("explodeDamage", num(k.explode_damage));
    c.set("health", std::move(x));
  }
  if (a.pickup) {
    json::Value x = json::Value::object();
    x.set("points", num(a.pickup->points));
    x.set("burstColor", hex_color(a.pickup->burst_color));
    x.set("respawn", num(a.pickup->respawn));
    x.set("sound", a.pickup->sound);
    x.set("heal", num(a.pickup->heal));
    x.set("ammo", a.pickup->ammo);
    c.set("pickup", std::move(x));
  }
  if (a.trigger) {
    json::Value x = json::Value::object();
    x.set("action", trigger_action_name(a.trigger->action));
    x.set("message", a.trigger->message);
    x.set("once", a.trigger->once);
    x.set("sound", a.trigger->sound);
    x.set("strength", num(a.trigger->strength));
    x.set("target", a.trigger->target);
    c.set("trigger", std::move(x));
  }
  if (a.rotator) {
    json::Value x = json::Value::object();
    x.set("rate", vec(a.rotator->rate));
    c.set("rotator", std::move(x));
  }
  if (a.mover) {
    json::Value x = json::Value::object();
    x.set("offset", vec(a.mover->offset));
    x.set("period", num(a.mover->period));
    x.set("phase", num(a.mover->phase));
    x.set("mode", mover_mode_name(a.mover->mode));
    c.set("mover", std::move(x));
  }
  if (a.city) {
    const CityComponent& k = *a.city;
    json::Value x = json::Value::object();
    x.set("seed", k.seed);
    x.set("blocks", k.blocks);
    x.set("pitch", num(k.pitch));
    x.set("street", num(k.street));
    x.set("maxHeight", num(k.max_height));
    x.set("trees", k.trees);
    x.set("traffic", k.traffic);
    x.set("nightWindows", k.night_windows);
    c.set("city", std::move(x));
  }
  if (a.audio) {
    const AudioComponent& k = *a.audio;
    json::Value x = json::Value::object();
    x.set("sound", k.sound);
    x.set("volume", num(k.volume));
    x.set("pitch", num(k.pitch));
    x.set("loop", k.loop);
    x.set("autoplay", k.autoplay);
    x.set("spatial", k.spatial);
    x.set("minDistance", num(k.min_distance));
    x.set("maxDistance", num(k.max_distance));
    x.set("rolloff", audio::rolloff_name(k.rolloff));
    x.set("bus", audio::bus_name(k.bus));
    x.set("doppler", num(k.doppler));
    x.set("pitchBySpeed", num(k.pitch_by_speed));
    x.set("delay", num(k.delay));
    c.set("audio", std::move(x));
  }
  if (a.logic) c.set("logic", logic::graph_to_level_json(*a.logic));
  o.set("components", std::move(c));
  return o;
}

bool actor_from_json(const json::Value& v, Actor& a, std::string* error) {
  if (!v.is_object()) { if (error) *error = "actor must be an object"; return false; }
  Reader r{v, error};
  r.uinteger("id", a.id);
  r.string("name", a.name);
  r.uinteger("parent", a.parent);
  r.string("folder", a.folder);
  r.boolean("hidden", a.hidden);
  r.boolean("locked", a.locked);
  r.boolean("template", a.is_template);
  if (const json::Value* t = r.find("transform")) {
    Reader tr{*t, error, "transform"};
    tr.vector("position", a.transform.position);
    tr.vector("rotation", a.transform.rotation);
    tr.vector("scale", a.transform.scale);
    if (!tr.done()) return false;
  }
  if (const json::Value* tags = r.find("tags"); tags && tags->is_array())
    for (const json::Value& t : tags->items())
      if (t.is_string()) a.tags.push_back(t.as_string());
  const json::Value* comps = r.find("components");
  if (comps && comps->is_object()) {
    const json::Value& c = *comps;
    // (the components there are: a key under "components" that is none of them is an error, kern/docs/app.md 2.)
    Reader cr{c, error, "components"};
    if (const json::Value* x = cr.find("mesh")) {
      MeshComponent m;
      Reader mr{*x, error, "mesh"};
      mr.enumeration("shape", kShapeNames, m.shape);
      mr.vector("size", m.size);
      mr.number("radius", m.radius, 0.001, 1e5);
      mr.number("height", m.height, 0.001, 1e5);
      mr.integer("segments", m.segments, 3, 128);
      mr.string("asset", m.asset);
      mr.known("material");
      mr.boolean("collision", m.collision);
      mr.number("friction", m.friction, 0, 10);
      mr.number("restitution", m.restitution, 0, 1);
      mr.number("rollingResistance", m.rolling_resistance, 0, 10);
      mr.string("surface", m.surface);
      if (!mr.done() || !read_material((*x)["material"], m.material, error)) return false;
      a.mesh = m;
    }
    if (const json::Value* x = cr.find("light")) {
      LightComponent l;
      Reader lr{*x, error, "light"};
      lr.color("color", l.color);
      lr.number("intensity", l.intensity, 0, 1e5);
      lr.number("range", l.range, 0.1, 1e4);
      if (!lr.done()) return false;
      a.light = l;
    }
    if (const json::Value* x = cr.find("body")) {
      BodyComponent b;
      Reader br{*x, error, "body"};
      br.enumeration("motion", kMotionNames, b.motion);
      br.number("mass", b.mass, 0, 1e9);
      br.number("linearDamping", b.linear_damping, 0, 1e4);
      br.number("angularDamping", b.angular_damping, 0, 1e4);
      br.number("gravityScale", b.gravity_scale, -100, 100);
      br.boolean("bullet", b.bullet);
      br.boolean("startAwake", b.start_awake);
      br.boolean("allowSleep", b.allow_sleep);
      br.flags("lockLinear", b.lock_linear);
      br.flags("lockAngular", b.lock_angular);
      br.vector("linearVelocity", b.linear_velocity);
      br.vector("angularVelocity", b.angular_velocity);
      br.string("impactSound", b.impact_sound);
      br.number("impactThreshold", b.impact_threshold, 0, 1e4);
      br.vector("centerOfMass", b.center_of_mass);
      br.numbers("inertia", b.inertia, -1e9, 1e9);
      if (!br.done()) return false;
      if (x->find("inertia") && !physics::valid_mass_properties(b.mass, b.center_of_mass, b.inertia)) {
        if (error) *error = "body: invalid explicit mass properties (mass, centre or inertia tensor)";
        return false;
      }
      a.body = b;
    }
    if (const json::Value* list = cr.find("colliders"); list && list->is_array())
      for (const json::Value& x : list->items()) {
        ColliderComponent k;
        Reader kr{x, error, "colliders"};
        kr.enumeration("shape", kColliderNames, k.shape);
        kr.vector("center", k.center);
        kr.vector("rotation", k.rotation);
        kr.vector("size", k.size);
        kr.number("radius", k.radius, 0.001, 1e5);
        kr.number("length", k.length, 0, 1e5);
        if (const json::Value* pts = kr.find("points"); pts && pts->is_array())
          for (const json::Value& q : pts->items()) {
            Vec3 p;
            if (q.is_array() && q.size() == 3) { p = {static_cast<f32>(q[0].as_number()), static_cast<f32>(q[1].as_number()), static_cast<f32>(q[2].as_number())}; k.points.push_back(p); }
          }
        kr.number("density", k.density, 0, 1e6);
        kr.number("friction", k.friction, 0, 10);
        kr.number("restitution", k.restitution, 0, 1);
        kr.number("rollingResistance", k.rolling_resistance, 0, 10);
        kr.string("surface", k.surface);
        kr.boolean("sensor", k.sensor);
        kr.uinteger("category", k.category);
        kr.uinteger("mask", k.mask);
        kr.integer("group", k.group, -32768, 32767);
        kr.string("impactSound", k.impact_sound);
        if (!kr.done()) return false;
        a.colliders.push_back(k);
      }
    if (const json::Value* list = cr.find("joints"); list && list->is_array())
      for (const json::Value& x : list->items()) {
        JointComponent j;
        Reader jr{x, error, "joints"};
        jr.enumeration("kind", kJointNames, j.kind);
        jr.uinteger("target", j.target);
        jr.vector("anchor", j.anchor);
        jr.vector("axis", j.axis);
        jr.boolean("collideConnected", j.collide_connected);
        jr.boolean("enableLimit", j.enable_limit);
        jr.number("lower", j.lower);
        jr.number("upper", j.upper);
        jr.boolean("enableMotor", j.enable_motor);
        jr.number("motorSpeed", j.motor_speed);
        jr.number("maxMotorForce", j.max_motor_force, 0, 1e9);
        jr.boolean("enableSpring", j.enable_spring);
        jr.number("springHertz", j.spring_hertz, 0, 1000);
        jr.number("springDamping", j.spring_damping, 0, 100);
        jr.number("length", j.length, 0, 1e5);
        jr.number("breakForce", j.break_force, 0, 1e12);
        jr.number("breakTorque", j.break_torque, 0, 1e12);
        jr.string("breakSound", j.break_sound);
        jr.boolean("servo", j.servo);
        jr.number("servoTarget", j.servo_target, -3600, 3600);
        jr.number("servoStiffness", j.servo_stiffness, 0, 1e9);
        jr.number("servoDamping", j.servo_damping, 0, 1e9);
        jr.number("servoFriction", j.servo_friction, 0, 1e9);
        // Reader keeps string_views until done(); keys must have static lifetime.
        static constexpr const char* loss_keys[] = {
          "servoLoss_stribeck", "servoLoss_motorLoad", "servoLoss_externalLoad",
          "servoLoss_motorStribeck", "servoLoss_externalStribeck", "servoLoss_motorQuad",
          "servoLoss_externalQuad", "servoLoss_stribeckSpeed", "servoLoss_stribeckAlpha", "servoLoss_viscous"
        };
        static_assert(sizeof loss_keys / sizeof *loss_keys == sizeof kServoLossFields / sizeof *kServoLossFields);
        for (std::size_t n = 0; n < sizeof loss_keys / sizeof *loss_keys; ++n)
          jr.number(loss_keys[n], j.servo_loss.*(kServoLossFields[n].member), 0, 1e9);
        for (const auto& f : kServoElectricalFields) jr.number(f.level_key,j.servo_electrical.*(f.member),f.lo,f.hi);
        jr.number("servoScale",j.servo_scale,0.001,1000);
        jr.number("servoCommandDelay",j.servo_command_delay,0,1);
        jr.boolean("servoPreviousMotorLoad",j.servo_previous_motor_load);
        if (const json::Value* ar = jr.find("reflectedArmature")) {
          if (!ar->is_number() || !std::isfinite(ar->as_number()) || ar->as_number() < 0)
            return jr.fail("reflectedArmature must be a finite nonnegative inertia");
          j.reflected_armature = ar->as_number();
        }
        if (const json::Value* train=jr.find("gearTrain")) {
          if (!train->is_array() || train->size()==0 || train->size()>16) return jr.fail("gearTrain must contain 1..16 physical meshes");
          for (const json::Value& v:train->items()) {
            Reader gr{v,error,"gearTrain"};
            GearStage g;
            if (!v.is_object()) return gr.fail("stage must be an object");
            auto exact_uint=[&](const char* key,u32& value) {
              const auto* n=gr.find(key);
              if (!n || !n->is_number() || !std::isfinite(n->as_number()) || n->as_number()<1 ||
                  n->as_number()>4294967295.0 || std::floor(n->as_number())!=n->as_number())
                return gr.fail(std::string(key)+" must be a positive integer");
              value=static_cast<u32>(n->as_number()); return true;
            };
            if (!exact_uint("shaft",g.shaft)||!exact_uint("pinionTeeth",g.pinion_teeth)||!exact_uint("wheelTeeth",g.wheel_teeth)) return false;
            gr.boolean("internal",g.internal_mesh);
            if (!gr.done()) return false;
            j.gear_train.push_back(g);
          }
        }
        jr.number("reference", j.reference, -360, 360);
        if (!jr.done()) return false;
        a.joints.push_back(j);
      }
    if (const json::Value* x = cr.find("controller")) {
      ControllerComponent k;
      Reader kr{*x, error, "controller"};
      kr.enumeration("mode", kControlNames, k.mode);
      kr.boolean("autonomous", k.autonomous);
      kr.string("gait", k.gait);
      kr.string("actions", k.actions);
      if (k.actions != "robot") k.actions = "training";
      kr.boolean("kernExtras", k.kern_extras);
      if (k.gait != "velstand" && k.gait != "alpha") k.gait = "velstand";
      kr.boolean("rollers", k.rollers);
      kr.number("servoDelay", k.servo_delay, 0, 1);
      kr.number("maxSpeed", k.max_speed, 0, 1000);
      kr.number("acceleration", k.acceleration, 0, 1000);
      kr.number("turnRate", k.turn_rate, 0, 3600);
      kr.number("jumpSpeed", k.jump_speed, 0, 200);
      kr.boolean("boost", k.boost);
      kr.number("boostSpeed", k.boost_speed, 0, 1000);
      kr.number("hoverHeight", k.hover_height, 0.05, 50);
      kr.enumeration("camera", kCameraNames, k.camera);
      kr.number("cameraDistance", k.camera_distance, 0, 500);
      kr.number("cameraHeight", k.camera_height, -100, 500);
      kr.number("cameraFov", k.camera_fov, 20, 120);
      kr.string("engineSound", k.engine_sound);
      kr.string("jumpSound", k.jump_sound);
      kr.string("boostSound", k.boost_sound);
      kr.number("crouchSpeed", k.crouch_speed, 0, 100);
      kr.number("eyeHeight", k.eye_height, 0.2, 10);
      kr.number("lookSensitivity", k.look_sensitivity, 0.05, 10);
      kr.boolean("headBob", k.head_bob);
      if (!kr.done()) return false;
      a.controller = k;
    }
    if (const json::Value* x = cr.find("weapon")) {
      WeaponComponent k;
      Reader wr{*x, error, "weapon"};
      wr.enumeration("kind", kWeaponNames, k.kind);
      wr.number("damage", k.damage, 0, 1e6);
      wr.number("fireRate", k.fire_rate, 1, 6000);
      wr.boolean("automatic", k.automatic);
      wr.integer("magazine", k.magazine, 1, 10000);
      wr.integer("reserve", k.reserve, 0, 1000000);
      wr.number("reloadTime", k.reload_time, 0, 60);
      wr.number("spread", k.spread, 0, 45);
      wr.number("aimSpread", k.aim_spread, 0, 45);
      wr.number("recoil", k.recoil, 0, 30);
      wr.number("range", k.range, 1, 10000);
      wr.number("headshot", k.headshot, 0, 100);
      wr.number("impulse", k.impulse, 0, 1e6);
      wr.integer("pellets", k.pellets, 1, 64);
      wr.number("aimFov", k.aim_fov, 5, 120);
      wr.string("fireSound", k.fire_sound);
      wr.string("reloadSound", k.reload_sound);
      if (!wr.done()) return false;
      a.weapon = k;
    }
    if (const json::Value* x = cr.find("health")) {
      HealthComponent k;
      Reader hr{*x, error, "health"};
      hr.number("maxHealth", k.max_health, 1, 1e7);
      hr.number("armor", k.armor, 0, 1e7);
      hr.number("regenDelay", k.regen_delay, 0, 1e5);
      hr.number("regenRate", k.regen_rate, 0, 1e6);
      hr.boolean("respawn", k.respawn);
      hr.number("respawnDelay", k.respawn_delay, 0, 1e5);
      hr.number("points", k.points, -1e6, 1e6);
      hr.string("hitSound", k.hit_sound);
      hr.string("deathSound", k.death_sound);
      hr.number("explodeRadius", k.explode_radius, 0, 1000);
      hr.number("explodeDamage", k.explode_damage, 0, 1e6);
      if (!hr.done()) return false;
      a.health = k;
    }
    if (const json::Value* x = cr.find("pickup")) {
      PickupComponent p;
      Reader pr{*x, error, "pickup"};
      pr.number("points", p.points, -1e6, 1e6);
      pr.color("burstColor", p.burst_color);
      pr.number("respawn", p.respawn, 0, 1e5);
      pr.string("sound", p.sound);
      pr.number("heal", p.heal, 0, 1e6);
      pr.integer("ammo", p.ammo, 0, 100000);
      if (!pr.done()) return false;
      a.pickup = p;
    }
    if (const json::Value* x = cr.find("trigger")) {
      TriggerComponent t;
      Reader tr{*x, error, "trigger"};
      tr.enumeration("action", kTriggerNames, t.action);
      tr.string("message", t.message);
      tr.boolean("once", t.once);
      tr.string("sound", t.sound);
      tr.number("strength", t.strength, 0, 1e5);
      tr.uinteger("target", t.target);
      if (!tr.done()) return false;
      a.trigger = t;
    }
    if (const json::Value* x = cr.find("rotator")) {
      RotatorComponent t;
      Reader tr{*x, error, "rotator"};
      tr.vector("rate", t.rate);
      if (!tr.done()) return false;
      a.rotator = t;
    }
    if (const json::Value* x = cr.find("mover")) {
      MoverComponent m;
      Reader mr{*x, error, "mover"};
      mr.vector("offset", m.offset);
      mr.number("period", m.period, 0.05, 1e5);
      mr.number("phase", m.phase, 0, 1);
      mr.enumeration("mode", kMoverNames, m.mode);
      if (!mr.done()) return false;
      a.mover = m;
    }
    if (const json::Value* x = cr.find("city")) {
      CityComponent k;
      Reader kr{*x, error, "city"};
      kr.uinteger("seed", k.seed);
      kr.integer("blocks", k.blocks, 1, 16);
      kr.number("pitch", k.pitch, 30, 400);
      kr.number("street", k.street, 6, 60);
      kr.number("maxHeight", k.max_height, 6, 400);
      kr.boolean("trees", k.trees);
      kr.integer("traffic", k.traffic, 0, 200);
      kr.boolean("nightWindows", k.night_windows);
      if (!kr.done()) return false;
      if (k.street > k.pitch * 0.5f) k.street = k.pitch * 0.5f;
      a.city = k;
    }
    if (const json::Value* x = cr.find("audio")) {
      AudioComponent k;
      Reader kr{*x, error, "audio"};
      kr.string("sound", k.sound);
      kr.number("volume", k.volume, 0, 4);
      kr.number("pitch", k.pitch, 0.05, 8);
      kr.boolean("loop", k.loop);
      kr.boolean("autoplay", k.autoplay);
      kr.boolean("spatial", k.spatial);
      kr.number("minDistance", k.min_distance, 0.01, 1e5);
      kr.number("maxDistance", k.max_distance, 0.02, 1e5);
      if (const json::Value* ro = kr.find("rolloff"); ro && (!ro->is_string() || !audio::parse_rolloff(ro->as_string(), k.rolloff))) kr.fail("rolloff: unknown value");
      if (const json::Value* bu = kr.find("bus"); bu && (!bu->is_string() || !audio::parse_bus(bu->as_string(), k.bus) || k.bus == audio::Bus::master)) kr.fail("bus: unknown value");
      kr.number("doppler", k.doppler, 0, 4);
      kr.number("pitchBySpeed", k.pitch_by_speed, -10, 10);
      kr.number("delay", k.delay, 0, 1e5);
      if (!kr.done()) return false;
      if (k.max_distance <= k.min_distance) k.max_distance = k.min_distance + 0.01f;
      a.audio = k;
    }
    if (const json::Value* x = cr.find("logic")) {
      logic::Graph g;
      std::map<std::string, std::string> marks;
      if (!logic::graph_from_level_json(*x, g, error, &marks)) {
        // (what of the engine changed since the level was written, by the marks it recorded)
        if (const std::string changed = logic::engine_changes(marks); error && !changed.empty()) *error += " (" + changed + ")";
        return false;
      }
      logic::cpp_names(g);  // (levels from before a Blueprint's names had to be C++ names)
      a.logic = std::move(g);
    }
    if (!cr.done()) return false;
  }
  return r.done();
}

std::vector<std::string> channel_names(const WorldSettings& w) {
  std::vector<std::string> names;
  std::string name;
  auto end = [&] {
    const std::size_t a = name.find_first_not_of(" \t"), b = name.find_last_not_of(" \t");
    if (names.size() < 32) names.push_back(a == std::string::npos ? std::string() : name.substr(a, b - a + 1));
    name.clear();
  };
  for (char c : w.channels) {
    if (c == ',') end();
    else name += c;
  }
  end();
  while (!names.empty() && names.back().empty()) names.pop_back();
  return names;
}

u32 channel_bits(const WorldSettings& w, std::string_view names) {
  const std::vector<std::string> have = channel_names(w);
  u32 bits = 0;
  std::size_t at = 0;
  while (at <= names.size()) {
    std::size_t comma = names.find(',', at);
    if (comma == std::string_view::npos) comma = names.size();
    std::string_view one = names.substr(at, comma - at);
    while (!one.empty() && (one.front() == ' ' || one.front() == '\t')) one.remove_prefix(1);
    while (!one.empty() && (one.back() == ' ' || one.back() == '\t')) one.remove_suffix(1);
    if (one == "*" || one == "All") return 0xffffffffu;
    for (std::size_t k = 0; k < have.size(); ++k)
      if (!one.empty() && have[k] == one) bits |= 1u << k;
    at = comma + 1;
  }
  return bits;
}

json::Value world_to_json(const WorldSettings& w) {
  json::Value o = json::Value::object();
  if (w.channels != "World") o.set("channels", w.channels);
  o.set("gravity", vec(w.gravity));
  o.set("substeps", w.substeps);
  o.set("stepHz", num(w.step_hz));
  o.set("timeOfDay", num(w.time_of_day));
  o.set("dayLength", num(w.day_length));
  o.set("sunAzimuth", num(w.sun_azimuth));
  o.set("fogDensity", num(w.fog_density));
  o.set("exposure", num(w.exposure));
  o.set("aoRadius", num(w.ao_radius));
  o.set("shadowDistance", num(w.shadow_distance));
  o.set("clouds", w.clouds);
  o.set("ground", w.ground);
  o.set("groundColor", hex_color(w.ground_color));
  o.set("groundFriction", num(w.ground_friction));
  o.set("groundRestitution", num(w.ground_restitution));
  if (!w.ground_surface.empty()) o.set("groundSurface", w.ground_surface);
  o.set("contactHertz", num(w.contact_hertz));
  o.set("contactDamping", num(w.contact_damping));
  o.set("contactSpeed", num(w.contact_speed));
  o.set("killZ", num(w.kill_z));
  o.set("title", w.title);
  o.set("goal", game_goal_name(w.goal));
  o.set("timeLimit", num(w.time_limit));
  o.set("scoreTarget", num(w.score_target));
  o.set("player", w.player);
  o.set("pawnTemplate", w.pawn_template);
  if (w.observer) o.set("observer", true);
  o.set("masterVolume", num(w.master_volume));
  o.set("music", w.music);
  o.set("musicVolume", num(w.music_volume));
  o.set("ambience", w.ambience);
  o.set("ambienceVolume", num(w.ambience_volume));
  o.set("reverb", num(w.reverb));
  o.set("doppler", num(w.doppler));
  return o;
}

bool overlay_world(const json::Value& keys, WorldSettings& w, std::string* error) {
  if (!keys.is_object()) { if (error) *error = "must be an object (keys of a level's \"world\")"; return false; }
  json::Value doc = world_to_json(w);
  for (const auto& [k, v] : keys.members()) {
    if (!doc.find(k)) {
      std::string names;
      for (const auto& [n, x] : doc.members()) names += (names.empty() ? "" : ", ") + n;
      if (error) *error = "unknown key \"" + k + "\" - one of " + names;
      return false;
    }
    doc.set(k, v);
  }
  WorldSettings out;
  std::string why;
  if (!world_from_json(doc, out, &why)) { if (error) *error = why; return false; }
  w = out;
  return true;
}

bool world_from_json(const json::Value& v, WorldSettings& w, std::string* error) {
  if (!v.is_object()) return true;
  Reader r{v, error, "world"};
  r.string("channels", w.channels);
  r.vector("gravity", w.gravity);
  r.integer("substeps", w.substeps, 1, 16);
  r.number("stepHz", w.step_hz, 15, 480);
  r.number("timeOfDay", w.time_of_day, 0, 1);
  r.number("dayLength", w.day_length, 0, 1e6);
  r.number("sunAzimuth", w.sun_azimuth, -360, 720);
  r.number("fogDensity", w.fog_density, 0, 0.1);
  r.number("exposure", w.exposure, 0.05, 20);
  r.number("aoRadius", w.ao_radius, 0, 50);
  r.number("shadowDistance", w.shadow_distance, 2, 2000);
  r.boolean("clouds", w.clouds);
  r.boolean("ground", w.ground);
  r.color("groundColor", w.ground_color);
  r.number("groundFriction", w.ground_friction, 0, 10);
  r.number("groundRestitution", w.ground_restitution, 0, 1);
  r.string("groundSurface", w.ground_surface);
  r.number("contactHertz", w.contact_hertz, 1, 1000);
  r.number("contactDamping", w.contact_damping, 0, 1000);
  r.number("contactSpeed", w.contact_speed, 0.01f, 100);
  r.number("killZ", w.kill_z, -1e5, 1e5);
  r.string("title", w.title);
  r.enumeration("goal", kGoalNames, w.goal);
  r.number("timeLimit", w.time_limit, 0, 1e6);
  r.number("scoreTarget", w.score_target, 0, 1e9);
  r.uinteger("player", w.player);
  r.string("pawnTemplate", w.pawn_template);
  r.boolean("observer", w.observer);
  r.number("masterVolume", w.master_volume, 0, 4);
  r.string("music", w.music);
  r.number("musicVolume", w.music_volume, 0, 4);
  r.string("ambience", w.ambience);
  r.number("ambienceVolume", w.ambience_volume, 0, 4);
  r.number("reverb", w.reverb, 0, 1);
  r.number("doppler", w.doppler, 0, 4);
  if (w.time_of_day >= 1) w.time_of_day = 0;
  return r.done();
}

json::Value to_json(const Level& level) {
  json::Value o = json::Value::object();
  o.set("format", "kern-level");
  o.set("version", 1);
  o.set("name", level.name);
  o.set("world", world_to_json(level.world));
  json::Value cam = json::Value::object();
  cam.set("position", vec(level.camera.position));
  cam.set("yaw", num(level.camera.yaw));
  cam.set("pitch", num(level.camera.pitch));
  o.set("camera", std::move(cam));
  o.set("nextId", level.next_id);
  json::Value actors = json::Value::array();
  for (const Actor& a : level.actors) actors.push(actor_to_json(a));
  o.set("actors", std::move(actors));
  json::Value tex = json::Value::array();
  for (const TextureAsset& t : level.textures) {
    json::Value x = json::Value::object();
    x.set("id", t.id);
    x.set("name", t.name);
    x.set("width", t.width);
    x.set("height", t.height);
    x.set("src", t.src ? *t.src : std::string());
    tex.push(std::move(x));
  }
  o.set("textures", std::move(tex));
  json::Value snd = json::Value::array();
  for (const SoundAsset& s : level.sounds) {
    json::Value x = json::Value::object();
    x.set("id", s.id);
    x.set("name", s.name);
    x.set("duration", num(s.duration));
    x.set("src", s.src ? *s.src : std::string());
    snd.push(std::move(x));
  }
  o.set("sounds", std::move(snd));
  if (!level.motions.empty()) {
    json::Value list = json::Value::array();
    for (const MotionAsset& m : level.motions) {
      json::Value x = json::Value::object();
      x.set("name", m.name);
      x.set("duration", num(m.duration));
      json::Value keys = json::Value::array();
      for (const MotionKey& k : m.keys) {
        json::Value e = json::Value::object();
        e.set("time", num(k.time));
        json::Value q = json::Value::array();
        for (f32 a : k.joints) q.push(num(a));
        e.set("joints", std::move(q));
        keys.push(std::move(e));
      }
      x.set("keys", std::move(keys));
      // The trained network: the ONNX file as Base64.
      if (m.onnx && !m.onnx->empty()) x.set("onnx", json::base64_encode(Span<const u8>(reinterpret_cast<const u8*>(m.onnx->data()), m.onnx->size())));
      list.push(std::move(x));
    }
    o.set("motions", std::move(list));
  }
  if (!level.logic.empty()) o.set("logic", logic::graph_to_level_json(level.logic));
  return o;
}

u32 default_player(const Level& level) {
  if (const Actor* a = level.find(level.world.player); a && a->controller && !template_of(level, a->id)) return a->id;
  for (const Actor& a : level.actors)
    if (a.controller && !template_of(level, a.id)) return a.id;
  return 0;
}

u32 template_of(const Level& level, u32 actor) {
  const Actor* a = level.find(actor);
  for (u32 hops = 0; a && hops < 4096; ++hops) {   // (a cycle of parents is no template: validate names it)
    if (a->is_template) return a->id;
    if (!a->parent) return 0;
    a = level.find(a->parent);
  }
  return 0;
}

std::string to_text(const Level& level, i32 indent) { return json::stringify(to_json(level), indent); }

namespace {
/// The engine's libraries are the engine's (kern/logic/engine_libraries.h): a level does not hold one, and each
/// Blueprint is given what it uses of them once it is read. False: an actor is called like one of them.
/// What of the engine changed since the Blueprint of the actor `name` was written ("": nothing, or none).
std::string engine_changed(const json::Value& doc, const std::string& name) {
  for (const json::Value& v : doc["actors"].items()) {
    if (v["name"].as_string() != name) continue;
    std::map<std::string, std::string> marks;
    if (const json::Value* e = v["components"].find("logic"); e && e->is_object())
      if (const json::Value* m = e->find("engine"); m && m->is_object())
        for (const auto& [lib, mark] : m->members()) marks[lib] = mark.as_string();
    const std::string changed = logic::engine_changes(marks);
    return changed.empty() ? "" : " (" + changed + ")";
  }
  return "";
}

bool hold_engine_libraries(Level& l, const json::Value& doc, std::string* error) {
  for (const Actor& a : l.actors)
    if (a.logic && logic::is_engine_library(a.name)) {
      if (error) *error = "actor \"" + a.name + "\": its Blueprint is called like the engine's library " + a.name + " - the engine's libraries are the engine's, a level does not hold them (a Blueprint names one in its uses)";
      return false;
    }
  const logic::Blueprints project = [&l](std::string_view name) -> const logic::Graph* {
    for (const Actor& a : l.actors)
      if (a.logic && a.name == name) return &*a.logic;
    return nullptr;
  };
  std::string why;
  if (!logic::hold_engine(l.logic, project, &why)) {
    if (error) *error = "the level's Blueprint: " + why;
    return false;
  }
  for (Actor& a : l.actors)
    if (a.logic && !logic::hold_engine(*a.logic, project, &why)) {
      if (error) *error = "actor \"" + a.name + "\": " + why + engine_changed(doc, a.name);
      return false;
    }
  return true;
}
}  // namespace

bool from_json(const json::Value& doc, Level& out, std::string* error) {
  if (!doc.is_object()) { if (error) *error = "a level must be a JSON object"; return false; }
  if (doc["format"].as_string() != "kern-level") { if (error) *error = "not a Kern level (format must be \"kern-level\")"; return false; }
  if (doc["version"].as_number(0) > 1) { if (error) *error = "level was written by a newer Kern Studio"; return false; }
  Level l;
  Reader r{doc, error};
  r.string("name", l.name);
  // (a level is a world: the project's settings stand in the project file, kern/game/project.h)
  if (doc.has("project")) { if (error) *error = "project: a level holds only its world - the settings belong in the project file (.kproject, kern/game/project.h)"; return false; }
  if (!world_from_json(doc["world"], l.world, error)) return false;
  for (const char* k : {"format", "version", "world", "logic", "actors", "textures", "sounds", "motions"}) r.known(k);
  if (const json::Value* c = r.find("camera")) {
    Reader cr{*c, error, "camera"};
    cr.vector("position", l.camera.position);
    cr.number("yaw", l.camera.yaw, -1e4, 1e4);
    cr.number("pitch", l.camera.pitch, -90, 90);
    if (!cr.done()) return false;
  }
  r.uinteger("nextId", l.next_id);
  if (!r.done()) return false;
  if (const json::Value* g = doc.find("logic"); g && !g->is_null()) {
    if (!logic::graph_from_level_json(*g, l.logic, error)) return false;
    if (const std::string e = world_export(l.logic); !e.empty()) { if (error) *error = "logic: " + e; return false; }
    logic::cpp_names(l.logic);  // (levels from before a Blueprint's names had to be C++ names)
  }
  const json::Value& actors = doc["actors"];
  if (!actors.is_null() && !actors.is_array()) { if (error) *error = "actors must be an array"; return false; }
  if (actors.size() > 100000) { if (error) *error = "too many actors"; return false; }
  std::unordered_set<ActorId> ids;
  for (const json::Value& v : actors.items()) {
    Actor a;
    if (!actor_from_json(v, a, error)) {
      if (error) *error = "actor \"" + v["name"].as_string() + "\": " + *error;
      return false;
    }
    if (a.logic)
      if (const std::string e = world_export(*a.logic); !e.empty()) {
        if (error) *error = "actor \"" + a.name + "\": " + e;
        return false;
      }
    if (!a.id || ids.count(a.id)) a.id = 0;  // re-assigned by add()
    if (a.id) ids.insert(a.id);
    l.add(std::move(a));
  }
  for (Actor& a : l.actors)
    if (a.parent && (!l.find(a.parent) || a.parent == a.id)) a.parent = 0;
  // Break parent cycles.
  for (Actor& a : l.actors) {
    std::unordered_set<ActorId> seen{a.id};
    for (Actor* p = l.find(a.parent); p; p = l.find(p->parent)) {
      if (seen.count(p->id)) { a.parent = 0; break; }
      seen.insert(p->id);
    }
  }
  // (an entry of a list: its keys too - "textures[2].sorce: unknown key - one of ...")
  auto entry_keys = [error](const json::Value& v, const char* list, std::size_t i, std::initializer_list<std::string_view> known) {
    const std::string e = json::unknown_key(v, known);
    if (!e.empty() && error) *error = std::string(list) + "[" + std::to_string(i) + "]." + e;
    return e.empty();
  };
  if (const json::Value* tex = doc.find("textures"); tex && tex->is_array())
    for (std::size_t i = 0; i < tex->size(); ++i) {
      const json::Value& v = (*tex)[i];
      if (!entry_keys(v, "textures", i, {"id", "name", "src", "width", "height"})) return false;
      TextureAsset t;
      t.id = v["id"].as_string();
      t.name = v["name"].as_string();
      t.src = std::make_shared<const std::string>(v["src"].as_string());
      t.width = static_cast<i32>(v["width"].as_number(0));
      t.height = static_cast<i32>(v["height"].as_number(0));
      if (t.id.empty() || t.src->rfind("data:image/", 0) != 0) continue;
      l.textures.push_back(std::move(t));
    }
  if (const json::Value* snd = doc.find("sounds"); snd && snd->is_array())
    for (std::size_t i = 0; i < snd->size(); ++i) {
      const json::Value& v = (*snd)[i];
      if (!entry_keys(v, "sounds", i, {"id", "name", "duration", "src"})) return false;
      SoundAsset s;
      s.id = v["id"].as_string();
      s.name = v["name"].as_string();
      s.duration = static_cast<f32>(std::clamp(v["duration"].as_number(0), 0.0, 1e6));
      s.src = std::make_shared<const std::string>(v["src"].as_string());
      if (s.id.empty() || s.id.rfind("builtin:", 0) == 0 || (s.src->rfind("data:audio/", 0) != 0 && s.src->rfind("data:video/", 0) != 0 && s.src->rfind("data:application/ogg", 0) != 0)) continue;
      l.sounds.push_back(std::move(s));
    }
  if (const json::Value* list = doc.find("motions"); list && list->is_array())
    for (std::size_t i = 0; i < list->size(); ++i) {
      const json::Value& v = (*list)[i];
      if (!entry_keys(v, "motions", i, {"name", "duration", "keys", "onnx"})) return false;
      for (std::size_t j = 0; j < v["keys"].size(); ++j)
        if (!entry_keys(v["keys"][j], ("motions[" + std::to_string(i) + "].keys").c_str(), j, {"time", "joints"})) return false;
      MotionAsset m;
      m.name = v["name"].as_string();
      if (!motion_name_ok(m.name) || l.motion(m.name)) continue;
      m.duration = static_cast<f32>(std::clamp(v["duration"].as_number(m.duration), static_cast<f64>(kMotionMinSeconds), static_cast<f64>(kMotionMaxSeconds)));
      for (const json::Value& e : v["keys"].items()) {
        MotionKey k;
        const json::Value& q = e["joints"];
        const f64 time = e["time"].as_number(-1);
        bool good = q.is_array() && q.size() == 14 && time >= 0 && time <= m.duration && m.keys.size() < kMotionMaxKeys && (m.keys.empty() || time > m.keys.back().time);
        for (std::size_t j = 0; good && j < 14; ++j) {
          const f64 a = q[j].as_number(1e9);
          good = std::fabs(a) <= kMotionMaxAngle;
          k.joints[j] = static_cast<f32>(a);
        }
        if (!good) continue;
        k.time = static_cast<f32>(time);
        m.keys.push_back(k);
      }
      std::string bytes;
      if (v["onnx"].is_string() && json::base64_decode(v["onnx"].as_string(), bytes) && !bytes.empty()) m.onnx = std::make_shared<const std::string>(std::move(bytes));
      l.motions.push_back(std::move(m));
    }
  if (!hold_engine_libraries(l, doc, error)) return false;
  out = std::move(l);
  return true;
}

bool from_text(std::string_view text, Level& out, std::string* error) {
  json::Value doc;
  if (!json::parse(text, doc, error)) return false;
  return from_json(doc, out, error);
}

bool sound_reference_ok(const Level& level, std::string_view ref) {
  if (ref.empty() || ref == "none" || ref == "auto") return true;
  if (ref.rfind("builtin:", 0) == 0) return audio::find_builtin(ref.substr(8)) != nullptr;
  return level.sound(ref) != nullptr;
}

ActorId servo_bus_owner(const Level& level, const Actor& actor) {
  const Actor* a=&actor;
  // Bounded even for malformed cyclic hierarchies.
  for (std::size_t n=0; n<level.actors.size(); ++n) {
    if (a->controller && a->controller->mode==ControlMode::walker) return a->id;
    const Actor* p=a->parent ? level.find(a->parent) : nullptr;
    if (!p) return a->id;
    a=p;
  }
  return actor.id;
}

namespace {
// Child inertia about the actual local hinge axis, using the parallel-axis
// theorem. This is the fixed-parent, isolated-link comparison, not the
// configuration-dependent effective inertia of the complete articulated tree.
f64 isolated_hinge_inertia(const Actor& a, const JointComponent& j) {
  if (!a.body || !a.body->explicit_inertia()) return 0;
  const auto& b = *a.body;
  return axial_link_inertia(b.mass, b.center_of_mass, b.inertia, j.anchor, j.axis);
}
std::string armature_issue(const Actor& a, const JointComponent& j) {
  const f64 axial = isolated_hinge_inertia(a, j);
  std::string msg = "unmodelled reflected rotor inertia " + std::to_string(j.reflected_armature) + " kg*m^2 (world units)";
  if (axial > 0) msg += "; ratio to isolated fixed-parent hinge inertia = " + std::to_string(j.reflected_armature / axial);
  else msg += "; isolated hinge inertia unknown";
  return msg + "; preview only, hardware release blocked";
}
} // namespace

GearTrainInfo gear_train_info(const Level& level,const Actor& output,const JointComponent& joint) {
  GearTrainInfo result;
  auto bad=[&](const char* message) { result.error=message; return result; };
  if (joint.gear_train.empty() || joint.gear_train.size()>16 || !joint.servo || joint.kind!=JointKind::hinge)
    return bad("a physical gear train requires an output hinge servo and 1..16 meshes");
  const ActorId housing=level.body_owner(joint.target);
  if (!housing || housing==output.id || !output.body || output.body->motion!=Motion::dynamic ||
      !output.body->explicit_inertia())
    return bad("gear output and housing must be distinct explicit rigid bodies");
  // Body tensors are already in world-scaled SI units; an additional actor
  // scale (or a mirrored/sheared hierarchy) would change geometry without
  // transforming the tensor. Reject it instead of repairing the mass.
  auto rigid_frame=[&](ActorId id) {
    const Mat4 m=level.world_matrix(id);
    const Vec3 x=m.transform_vector({1,0,0}),y=m.transform_vector({0,1,0}),z=m.transform_vector({0,0,1});
    constexpr f32 eps=1e-4f;
    return std::fabs(dot(x,x)-1)<eps && std::fabs(dot(y,y)-1)<eps && std::fabs(dot(z,z)-1)<eps &&
           std::fabs(dot(x,y))<eps && std::fabs(dot(x,z))<eps && std::fabs(dot(y,z))<eps &&
           dot(cross(x,y),z)>1-eps;
  };
  if (!rigid_frame(output.id)||!rigid_frame(housing)) return bad("physical gear body frames must be unscaled and right-handed");
  const Vec3 output_axis=normalize(level.world_matrix(output.id).transform_vector(joint.axis));
  auto tooth_shapes=[&](ActorId body) {
    std::vector<const ColliderComponent*> shapes;
    for (const Actor& a:level.actors) if (level.body_owner(a.id)==body)
      for (const ColliderComponent& c:a.colliders)
        if (!c.sensor && (c.shape==ColliderShape::box || (c.shape==ColliderShape::hull && c.points.size()>=4)))
          shapes.push_back(&c);
    return shapes;
  };
  auto meshes_collide=[&](ActorId a,ActorId b) {
    for (const Actor& x:level.actors) {
      const ActorId owner=level.body_owner(x.id);
      if (owner!=a && owner!=b) continue;
      for (const auto& j:x.joints)
        if (j.kind==JointKind::no_collision && level.body_owner(j.target)==(owner==a?b:a)) return false;
    }
    const auto aa=tooth_shapes(a),bb=tooth_shapes(b);
    if (aa.size()<2 || bb.size()<2) return false;
    for (const auto* x:aa) for (const auto* y:bb) {
      if (x->group!=0 && x->group==y->group) { if (x->group>0) return true; continue; }
      if ((x->category&y->mask) && (y->category&x->mask)) return true;
    }
    return false;
  };
  std::vector<ActorId> used;
  std::vector<f64> inertias;
  for (std::size_t n=0;n<joint.gear_train.size();++n) {
    const GearStage& g=joint.gear_train[n];
    const Actor* a=level.find(g.shaft);
    if (!a || a->id==output.id || a->id==housing ||
        std::find(used.begin(),used.end(),g.shaft)!=used.end() ||
        template_of(level,a->id)!=template_of(level,output.id))
      return bad("gear shaft is missing, repeated, or outside its assembly");
    if (!rigid_frame(a->id)) return bad("physical shaft frame must be unscaled and right-handed");
    if (!a->body || a->body->motion!=Motion::dynamic || !a->body->explicit_inertia() ||
        !physics::valid_mass_properties(a->body->mass,a->body->center_of_mass,a->body->inertia))
      return bad("gear shaft needs measured positive rigid-body mass properties");
    for (int i=0;i<3;++i) if (a->body->lock_linear[i] || a->body->lock_angular[i])
      return bad("gear shaft must use its physical bearing, not world-axis locks");
    const JointComponent* bearing=nullptr;
    for (const auto& b:a->joints) {
      if (b.kind==JointKind::no_collision) continue;
      if (bearing || b.kind!=JointKind::hinge || b.servo || b.enable_spring || b.enable_motor || b.enable_limit ||
          !b.gear_train.empty() || b.reflected_armature!=0 || level.body_owner(b.target)!=housing)
        return bad("gear shaft requires exactly one free native hinge on the common housing");
      bearing=&b;
    }
    if (!bearing || !finite(bearing->axis) || length(bearing->axis)<1e-6f)
      return bad("gear shaft has no valid physical bearing");
    const Vec3 axis=normalize(level.world_matrix(a->id).transform_vector(bearing->axis));
    if (dot(axis,output_axis)<0.9999f)
      return bad("fixed-axis gear shafts must have parallel and consistently oriented axes");
    if (g.pinion_teeth<3 || g.wheel_teeth<3 || g.pinion_teeth>10000 || g.wheel_teeth>10000 ||
        (g.internal_mesh && g.wheel_teeth<=g.pinion_teeth))
      return bad("invalid gear tooth counts");
    const ActorId driven=n+1<joint.gear_train.size()?joint.gear_train[n+1].shaft:output.id;
    if (!meshes_collide(g.shaft,driven))
      return bad("physical tooth colliders missing or collision filtering disables the gear mesh");
    const f64 inertia=isolated_hinge_inertia(*a,*bearing);
    if (!(inertia>0)) return bad("invalid rotating shaft inertia");
    used.push_back(g.shaft); inertias.push_back(inertia);
  }
  // The actual shafts supply kinetic energy. The tooth-count ratio is used only
  // to refer electrical units and audit the fixed-housing energy, not to move bodies.
  f64 ratio=1;
  for (std::size_t n=joint.gear_train.size();n>0;--n) {
    const GearStage& g=joint.gear_train[n-1];
    ratio*=(g.internal_mesh?1.0:-1.0)*static_cast<f64>(g.wheel_teeth)/g.pinion_teeth;
    result.reflected_inertia+=ratio*ratio*inertias[n-1];
  }
  if (!std::isfinite(ratio)||std::fabs(ratio)<1e-6||std::fabs(ratio)>1e6||
      !std::isfinite(result.reflected_inertia)) return bad("gear ratio or reflected inertia is outside representable range");
  result.ratio=ratio; result.valid=true;
  return result;
}

std::vector<Issue> hardware_release_issues(const Level& level) {
  std::vector<Issue> out;
  for (const Actor& a : level.actors)
    for (const JointComponent& j : a.joints) {
      if (!j.gear_train.empty()) {
        const auto info=gear_train_info(level,a,j);
        if (!info.valid) out.push_back({true,a.id,"physical gear train: "+info.error});
      } else if (!std::isfinite(j.reflected_armature) || j.reflected_armature != 0)
        out.push_back({true, a.id, armature_issue(a, j)});
    }
  // No evidence ingestion/verification pipeline exists yet. Never accept a
  // serialized boolean or a simulation-only test as hardware certification.
  out.push_back({true, 0, "hardware release blocked: verified physical Sim-to-Real evidence required"});
  return out;
}
bool hardware_release_ready(const Level& level) { return hardware_release_issues(level).empty(); }

std::vector<Issue> validate(const Level& level) {
  std::vector<Issue> out;
  if (const std::string e = world_export(level.logic); !e.empty()) out.push_back({true, 0, "the level's graph: " + e});
  std::unordered_set<ActorId> ids;
  std::unordered_map<ActorId, ServoElectrical> supplies;
  std::unordered_set<ActorId> claimed_shafts;
  u32 players = 0;
  for (const Actor& a : level.actors) {
    const std::string who = "\"" + (a.name.empty() ? std::string("actor ") + std::to_string(a.id) : a.name) + "\"";
    auto error = [&](const std::string& t) { out.push_back({true, a.id, who + ": " + t}); };
    auto warn = [&](const std::string& t) { out.push_back({false, a.id, who + ": " + t}); };
    if (!a.id || ids.count(a.id)) error("duplicate or missing id");
    if (a.logic)
      if (const std::string e = world_export(*a.logic); !e.empty()) error(e);
    ids.insert(a.id);
    if (a.parent && !level.find(a.parent)) error("parent does not exist");
    if (!finite(a.transform.position) || !finite(a.transform.rotation) || !finite(a.transform.scale)) error("transform is not finite");
    for (int i = 0; i < 3; ++i)
      if (std::fabs(a.transform.scale[i]) < 1e-4f) { error("scale must not be zero"); break; }
    if (a.body) {
      const BodyComponent& b = *a.body;
      bool explicit_tensor = false;
      for (f32 v : b.inertia) explicit_tensor |= v != 0;
      if (explicit_tensor && !physics::valid_mass_properties(b.mass, b.center_of_mass, b.inertia))
        error("invalid explicit mass properties (mass, centre or inertia tensor)");
    }
    for (const JointComponent& j : a.joints) {
      if (j.target == a.id) error("a joint cannot connect an actor to itself");
      else if (j.target && !level.find(j.target)) error("joint target does not exist");
      if (!finite(j.axis) || length(j.axis) < 1e-6f) error("joint axis must be finite and nonzero");
      if (!std::isfinite(j.reflected_armature) || j.reflected_armature < 0 ||
          (j.reflected_armature > 0 && j.kind != JointKind::hinge)) error("invalid reflected rotor inertia");
      else if (j.reflected_armature > 0 && j.gear_train.empty()) {
        warn(armature_issue(a,j));
        if (j.servo) {
          const f64 inertia=isolated_hinge_inertia(a,j);
          const f64 dt=1.0/(static_cast<f64>(clamp(level.world.step_hz,15.0f,480.0f))*clamp(level.world.substeps,1,64));
          if (inertia>0 && dt*j.servo_damping/inertia>2)
            warn("sampled electrical damping is stiff relative to isolated hinge inertia; timestep convergence must be measured");
        }
      }
      if (j.servo && (j.kind != JointKind::hinge || j.enable_spring ||
          !std::isfinite(j.max_motor_force) || j.max_motor_force <= 0 ||
          !std::isfinite(j.servo_stiffness) || j.servo_stiffness < 0 ||
          !std::isfinite(j.servo_damping) || j.servo_damping < 0 ||
          !std::isfinite(j.servo_friction) || j.servo_friction < 0 || !valid_servo_loss(j.servo_loss) ||
          !valid_servo_electrical(j.servo_electrical) || !std::isfinite(j.servo_scale) || j.servo_scale <= 0 ||
          !std::isfinite(j.servo_command_delay) || j.servo_command_delay < 0 || j.servo_command_delay > 1 ||
          !std::isfinite(j.servo_target) || (j.enable_limit &&
          (!std::isfinite(j.lower) || !std::isfinite(j.upper) || j.lower > j.upper))))
        error("invalid bounded torque hinge servo");
      if (!j.gear_train.empty()) {
        const auto info=gear_train_info(level,a,j);
        if (!info.valid) error("physical gear train: "+info.error);
        else {
          for (const auto& g:j.gear_train) if (!claimed_shafts.insert(g.shaft).second)
            error("a physical gear shaft cannot belong to two actuators");
          warn("physical gear train ratio "+std::to_string(info.ratio)+
               "; fixed-housing reflected inertia "+std::to_string(info.reflected_inertia)+
               "; signed difference to reference "+std::to_string(info.reflected_inertia-j.reflected_armature));
        }
      }
      if (j.servo) {
        const auto [it,inserted]=supplies.emplace(servo_bus_owner(level,a),j.servo_electrical);
        if (!inserted && !same_servo_supply(it->second,j.servo_electrical)) error("conflicting settings on shared servo supply");
      }
      if (!a.body) warn("a joint needs a body on its actor (it is ignored)");
      if (const Actor* t = j.target ? level.find(j.target) : nullptr) {
        const bool collides = t->body || level.body_owner(t->id) || !t->colliders.empty() || (t->mesh && t->mesh->collision);
        if (!collides) warn("joint target has neither a body nor collision (the joint is ignored)");
      }
    }
    auto sound = [&](std::string_view ref, const char* what) {
      if (!sound_reference_ok(level, ref)) warn(std::string(what) + " \"" + std::string(ref) + "\" does not exist (it is silent)");
    };
    if (a.body) sound(a.body->impact_sound, "impact sound");
    for (const ColliderComponent& c : a.colliders) sound(c.impact_sound, "collider impact sound");
    for (const JointComponent& j : a.joints) sound(j.break_sound, "joint break sound");
    if (a.controller) { sound(a.controller->engine_sound, "engine sound"); sound(a.controller->jump_sound, "jump sound"); sound(a.controller->boost_sound, "boost sound"); }
    if (a.weapon) { sound(a.weapon->fire_sound, "fire sound"); sound(a.weapon->reload_sound, "reload sound"); }
    if (a.health) { sound(a.health->hit_sound, "hit sound"); sound(a.health->death_sound, "down sound"); }
    if (a.weapon && !(a.controller && a.controller->mode == ControlMode::soldier)) warn("a weapon is only used by a Soldier player controller");
    if (a.pickup) sound(a.pickup->sound, "pickup sound");
    if (a.trigger) sound(a.trigger->sound, "trigger sound");
    if (a.audio) {
      sound(a.audio->sound, "audio source sound");
      if (a.audio->sound.empty() || a.audio->sound == "none" || a.audio->sound == "auto") warn("the audio source has no sound");
    }
    if (a.controller && !template_of(level, a.id)) ++players;   // (a template's is no player of the world)
    if (a.controller && !a.body) error("a controller needs a body on the same actor");
    if (a.controller && a.body && a.body->motion != Motion::dynamic) warn("a controller only drives dynamic bodies");
    if (a.city && a.parent) error("a city must be a top-level actor");
    if (a.is_template && a.parent) error("a template must be a top-level actor (it has a parent)");
    if (a.is_template)
      for (const Actor& b : level.actors)
        if (b.is_template && b.id != a.id && b.name == a.name) { error("two templates are called so (GameWorld::spawn finds a template by its name)"); break; }
    for (const JointComponent& j : a.joints)
      if (j.target && level.find(j.target) && template_of(level, a.id) != template_of(level, j.target))
        error("a joint connects a template's actor with one outside of it (a template is copied whole)");
    if ((a.pickup || a.trigger) && !a.colliders.empty()) {
      bool sensor = false;
      for (const ColliderComponent& c : a.colliders) sensor |= c.sensor;
      if (!sensor) warn("pickups and triggers react to sensor colliders; none is marked as sensor");
    }
  }
  for (const char* ref : {level.world.music.c_str(), level.world.ambience.c_str()})
    if (!sound_reference_ok(level, ref)) out.push_back({false, 0, std::string("world sound \"") + ref + "\" does not exist (it is silent)"});
  if (players > 1) out.push_back({false, 0, "more than one actor has a player controller; the first one is possessed"});
  // Spawn Actor names a template of the level (kern/docs/runtime_actors.md): a check that knows the level - the node
  // alone is valid with its default (it is the library's; which templates there are, the level says).
  {
    std::string names;
    for (const Actor& a : level.actors) if (a.is_template) names += (names.empty() ? "" : ", ") + a.name;
    auto spawns = [&](const logic::Graph& g, ActorId owner, const std::string& who) {
      for (const logic::Node& n : g.nodes) {
        if (n.type != "actor.spawn") continue;
        const std::string t = n.param("template", "");
        bool known = false;
        for (const Actor& a : level.actors) known |= a.is_template && a.name == t;
        if (known) continue;
        const std::string have = names.empty() ? "the level has none (an actor with \"template\": true)" : "its templates: " + names;
        out.push_back({true, owner, who + ": Spawn Actor (node " + std::to_string(n.id) + ") " +
                                        (t.empty() ? "names no template - " : "names no template of the level: \"" + t + "\" - ") + have});
      }
    };
    spawns(level.logic, 0, "the level's graph");
    for (const Actor& a : level.actors)
      if (a.logic) spawns(*a.logic, a.id, "\"" + (a.name.empty() ? "actor " + std::to_string(a.id) : a.name) + "\"");
  }
  if (!level.world.pawn_template.empty()) {
    const Actor* t = nullptr;
    std::string names;
    for (const Actor& a : level.actors)
      if (a.is_template) { names += (names.empty() ? "" : ", ") + a.name; if (a.name == level.world.pawn_template) t = &a; }
    if (!t) out.push_back({true, 0, "world.pawnTemplate \"" + level.world.pawn_template + "\" is no template of the level (its templates: " + (names.empty() ? std::string("none") : names) + ")"});
    else if (!t->controller) out.push_back({true, t->id, "world.pawnTemplate \"" + t->name + "\": the template has no player controller"});
  }
  if (level.world.player && template_of(level, level.world.player))
    out.push_back({true, level.world.player, "world.player is a template or a part of one (a template is not in the world)"});
  if (level.world.goal == GameGoal::reach_goal) {
    bool goal = false;
    for (const Actor& a : level.actors) goal |= a.trigger && a.trigger->action == TriggerAction::goal;
    if (!goal) out.push_back({false, 0, "the win condition is \"reach goal\" but no trigger is a goal"});
  }
  return out;
}

}  // namespace kern::game
