#include "kern/physics/physics.h"
#include "kern/core/dmath.h"

#include <algorithm>
#include <cfloat>
#if !defined(__wasi__)
#include <mutex>
#endif

#include "box3d/box3d.h"
#include "box3d/collision.h"

namespace kern::physics {

namespace {

b3Vec3 bv(Vec3 v) { return {v.x, v.y, v.z}; }
Vec3 kv(b3Vec3 v) { return {v.x, v.y, v.z}; }
b3Quat bq(Quat q) {
  const f32 n = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
  if (!(n > 1e-12f) || !std::isfinite(n)) return {{0, 0, 0}, 1};
  return {{q.x / n, q.y / n, q.z / n}, q.w / n};
}
Quat kq(b3Quat q) { return {q.v.x, q.v.y, q.v.z, q.s}; }
b3Transform bt(const Pose& p) { return {bv(p.position), bq(p.rotation)}; }

b3WorldId world_id(u32 w) { return b3LoadWorldId(w); }
#if defined(__wasi__)
struct WorldTableLock {};  // one thread
#else
std::mutex& world_table_mutex() {
  static std::mutex m;
  return m;
}
struct WorldTableLock {
  std::lock_guard<std::mutex> guard{world_table_mutex()};
};
#endif
b3BodyId body_id(Body b) { return b3LoadBodyId(b.id); }
b3ShapeId shape_id(Shape s) { return b3LoadShapeId(s.id); }
b3JointId joint_id(Joint j) { return b3LoadJointId(j.id); }
Body body_of(b3BodyId id) { return {B3_IS_NULL(id) ? 0 : b3StoreBodyId(id)}; }
Shape shape_of(b3ShapeId id) { return {B3_IS_NULL(id) ? 0 : b3StoreShapeId(id)}; }
Joint joint_of(b3JointId id) { return {B3_IS_NULL(id) ? 0 : b3StoreJointId(id)}; }

bool finite_vec(Vec3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
bool finite_quat(Quat q) { return std::isfinite(q.x) && std::isfinite(q.y) && std::isfinite(q.z) && std::isfinite(q.w); }

Body shape_body_checked(b3ShapeId s) { return b3Shape_IsValid(s) ? body_of(b3Shape_GetBody(s)) : Body{}; }

void fill_base(b3JointDef& base, const JointSettings& s) {
  base.bodyIdA = body_id(s.body_a);
  base.bodyIdB = body_id(s.body_b);
  base.localFrameA = bt(s.frame_a);
  base.localFrameB = bt(s.frame_b);
  base.collideConnected = s.collide_connected;
  if (s.constraint_hertz > 0) base.constraintHertz = s.constraint_hertz;
  if (s.constraint_damping_ratio > 0) base.constraintDampingRatio = s.constraint_damping_ratio;
}

}  // namespace

Version version() {
  const b3Version v = b3GetVersion();
  return {v.major, v.minor, v.revision};
}

Pose frame_from_axis(Vec3 anchor, Vec3 axis, bool x_axis) {
  Pose p;
  p.position = anchor;
  const f32 len = length(axis);
  if (!(len > 1e-8f) || !finite_vec(axis)) return p;
  const Vec3 from = x_axis ? Vec3{1, 0, 0} : Vec3{0, 0, 1};
  const Vec3 to = axis / len;
  const f32 d = dot(from, to);
  if (d > 1 - 1e-7f) return p;
  if (d < -1 + 1e-7f) {
    // 180 degrees about any axis perpendicular to `from`.
    Vec3 ortho = cross(from, Vec3{1, 0, 0});
    if (length(ortho) < 1e-6f) ortho = cross(from, Vec3{0, 1, 0});
    ortho = normalize(ortho);
    p.rotation = {ortho.x, ortho.y, ortho.z, 0};
    return p;
  }
  const Vec3 c = cross(from, to);
  Quat q{c.x, c.y, c.z, 1 + d};
  const f32 n = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
  p.rotation = {q.x / n, q.y / n, q.z / n, q.w / n};
  return p;
}

// ---------------------------------------------------------------------------
// surfaces

const char* surface_name(Surface s) {
  switch (s) {
    case Surface::cloth: return "cloth";
    case Surface::tpu: return "tpu";
    case Surface::floor: return "floor";
    default: return "";
  }
}

bool parse_surface(const std::string& name, Surface& out) {
  for (Surface s : {Surface::none, Surface::cloth, Surface::tpu, Surface::floor})
    if (name == surface_name(s)) { out = s; return true; }
  return false;
}

f32 surface_friction(Surface a, Surface b) {
  if (a > b) std::swap(a, b);
  // Static friction of dry pairs (Coulomb, as the solver uses one coefficient):
  // cotton knit on cotton knit 0.5 (cotton thread on thread 0.3, knitted fabric on itself 0.4-0.6),
  // TPU (the beak's soft printed pads) on cotton 0.8 (elastomers on textiles 0.6-1.0, the softer
  // the higher), cotton on a wooden or laminate floor 0.4 (cloth on wood 0.3-0.5).
  if (a == Surface::cloth && b == Surface::cloth) return 0.5f;
  if (a == Surface::cloth && b == Surface::tpu) return 0.8f;
  if (a == Surface::cloth && b == Surface::floor) return 0.4f;
  return -1;
}

namespace {
// A shape's Box3D material id: its surface in the low byte, its priority (ShapeMaterial::priority) above.
// Bit 16: the shape's world combines equal priorities as MuJoCo does (WorldSettings::mujoco_friction).
// Bit 17: the shape's condim is 1 (ShapeMaterial::condim).
constexpr uint64_t kMujocoFriction = 1ull << 16;
constexpr uint64_t kCondimOne = 1ull << 17;
uint64_t material_id(const ShapeMaterial& m, bool mujoco) {
  return static_cast<uint64_t>(m.surface) | (static_cast<uint64_t>(std::clamp(m.priority, 0, 255)) << 8) | (mujoco ? kMujocoFriction : 0) |
         (m.condim == 1 ? kCondimOne : 0);
}
float pair_friction(float fa, uint64_t ida, float fb, uint64_t idb) {
  const uint64_t pa = (ida >> 8) & 0xff, pb = (idb >> 8) & 0xff;
  // MuJoCo's condim of the pair (mj_contactParam): the higher priority's, else the larger; 1 has no friction
  const bool one_a = (ida & kCondimOne) != 0, one_b = (idb & kCondimOne) != 0;
  if (pa != pb ? (pa > pb ? one_a : one_b) : (one_a && one_b)) return 0;
  if (pa != pb) return pa > pb ? fa : fb;  // MuJoCo: the geom with the higher priority sets the friction
  const uint64_t ma = ida & 0xff, mb = idb & 0xff;
  const f32 f = ma && mb && ma <= 3 && mb <= 3 ? surface_friction(static_cast<Surface>(ma), static_cast<Surface>(mb)) : -1.0f;
  if (f >= 0) return f;
  if ((ida | idb) & kMujocoFriction) return max_of(fa, fb);  // MuJoCo: equal priority, the larger (mj_contactParam)
  return sqrtf(fa * fb);
}
}  // namespace

// ---------------------------------------------------------------------------
// world

void set_length_units(f32 units_per_metre) {
  if (std::isfinite(units_per_metre) && units_per_metre > 0) b3SetLengthUnitsPerMeter(units_per_metre);
}
f32 length_units() { return b3GetLengthUnitsPerMeter(); }

bool World::create(const WorldSettings& s) {
  destroy();
  if (!finite_vec(s.gravity)) return fail("non-finite gravity");
  b3WorldDef def = b3DefaultWorldDef();
  def.gravity = bv(s.gravity);
  def.enableSleep = s.enable_sleep;
  def.enableContinuous = s.enable_continuous;
  def.restitutionThreshold = max_of(0.0f, s.restitution_threshold);
  def.restitutionIterations = std::clamp(s.restitution_iterations, 0, 63);
  def.enableRestitutionPropagation = s.restitution_propagation;
  def.hitEventThreshold = max_of(0.0f, s.hit_event_threshold);
  if (s.contact_hertz > 0) def.contactHertz = s.contact_hertz;
  if (s.contact_damping_ratio > 0) def.contactDampingRatio = s.contact_damping_ratio;
  if (s.contact_speed > 0) def.contactSpeed = s.contact_speed;
  if (s.maximum_linear_speed > 0) def.maximumLinearSpeed = s.maximum_linear_speed;
  def.frictionCallback = pair_friction;
  def.workerCount = 1;  // single-threaded WebAssembly: no scheduler threads
  b3WorldId id;
  {
    // Box3D keeps its worlds in one global table: creating and destroying them is not thread-safe
    // (the Lehrer runs a world per environment on several threads).
    WorldTableLock lock;
    id = b3CreateWorld(&def);
  }
  if (!b3World_IsValid(id)) return fail("Box3D could not create a world (too many worlds?)");
  world_ = b3StoreWorldId(id);
  settings_ = s;
  steps_ = 0;
  return true;
}

void World::destroy() {
  if (world_) {
    const b3WorldId id = world_id(world_);
    WorldTableLock lock;
    if (b3World_IsValid(id)) b3DestroyWorld(id);
  }
  world_ = 0;
  for (auto& [k, m] : shape_meshes_) b3DestroyMesh(static_cast<b3MeshData*>(m));
  shape_meshes_.clear();
  body_users_.clear();
  motion_locks_.clear();
  geared_.clear();
  limbs_.clear();
  momenta_.clear();
  lock_anchor_ = 0;
  shape_users_.clear();
  contact_begin_.clear();
  contact_end_.clear();
  sensor_begin_.clear();
  sensor_end_.clear();
  hits_.clear();
  steps_ = 0;
}

bool World::valid() const { return world_ && b3World_IsValid(world_id(world_)); }

Body World::create_body(const BodySettings& s) {
  if (!valid()) { fail("physics world not created"); return {}; }
  if (!finite_vec(s.position) || !finite_quat(s.rotation) || !finite_vec(s.linear_velocity) || !finite_vec(s.angular_velocity)) {
    fail("non-finite body state");
    return {};
  }
  b3BodyDef def = b3DefaultBodyDef();
  def.type = s.type == BodyType::fixed ? b3_staticBody : s.type == BodyType::kinematic ? b3_kinematicBody : b3_dynamicBody;
  def.position = bv(s.position);
  def.rotation = bq(s.rotation);
  def.linearVelocity = bv(s.linear_velocity);
  def.angularVelocity = bv(s.angular_velocity);
  def.linearDamping = max_of(0.0f, s.linear_damping);
  def.angularDamping = max_of(0.0f, s.angular_damping);
  def.gravityScale = std::isfinite(s.gravity_scale) ? s.gravity_scale : 1.0f;
  def.enableSleep = s.enable_sleep;
  def.isAwake = s.awake;
  def.isEnabled = s.enabled;
  def.isBullet = s.bullet;
  const b3BodyId id = b3CreateBody(world_id(world_), &def);
  const Body body = body_of(id);
  if (!body.valid()) { fail("Box3D rejected the body"); return {}; }
  body_users_[body.id] = s.user;
  return body;
}

void World::destroy_body(Body body) {
  if (!body_valid(body)) return;
  const b3BodyId id = body_id(body);
  // Forget the shapes of this body.
  const int count = b3Body_GetShapeCount(id);
  std::vector<b3MeshData*> free_after;
  if (count > 0) {
    std::vector<b3ShapeId> shapes(static_cast<std::size_t>(count));
    b3Body_GetShapes(id, shapes.data(), count);
    for (b3ShapeId s : shapes) {
      const u64 k = b3StoreShapeId(s);
      shape_users_.erase(k);
      auto it = shape_meshes_.find(k);
      if (it != shape_meshes_.end()) { free_after.push_back(static_cast<b3MeshData*>(it->second)); shape_meshes_.erase(it); }
    }
  }
  ++topology_;
  b3DestroyBody(id);
  body_users_.erase(body.id);
  motion_locks_.erase(body.id);  // (its lock joint went with it)
  // the shapes are gone: their triangle data can go (it was referenced, not copied)
  for (b3MeshData* m : free_after) b3DestroyMesh(m);
}

void World::destroy_shape(Shape shape) {
  if (!valid() || !shape.valid()) return;
  const b3ShapeId id = shape_id(shape);
  if (!b3Shape_IsValid(id)) return;
  const bool dynamic = b3Body_GetType(b3Shape_GetBody(id)) == b3_dynamicBody;
  b3DestroyShape(id, dynamic);
  shape_users_.erase(shape.id);
  auto it = shape_meshes_.find(shape.id);
  if (it != shape_meshes_.end()) { b3DestroyMesh(static_cast<b3MeshData*>(it->second)); shape_meshes_.erase(it); }
}

bool World::body_valid(Body body) const { return valid() && body.valid() && b3Body_IsValid(body_id(body)); }

Shape World::create_shape(Body body, const ShapeSettings& s) {
  if (!body_valid(body)) { fail("shape needs a valid body"); return {}; }
  if (!finite_vec(s.center) || !finite_quat(s.rotation)) { fail("non-finite shape placement"); return {}; }
  const ShapeMaterial& m = s.material;
  b3ShapeDef def = b3DefaultShapeDef();
  def.density = max_of(0.0001f, std::isfinite(m.density) ? m.density : 1.0f);
  def.baseMaterial.friction = max_of(0.0f, std::isfinite(m.friction) ? m.friction : 0.0f);
  def.baseMaterial.restitution = std::clamp(std::isfinite(m.restitution) ? m.restitution : 0.0f, 0.0f, 1.0f);
  def.baseMaterial.rollingResistance = max_of(0.0f, std::isfinite(m.rolling_resistance) ? m.rolling_resistance : 0.0f);
  def.baseMaterial.userMaterialId = material_id(m, settings_.mujoco_friction);
  def.isSensor = m.sensor;
  def.filter.categoryBits = m.category_bits;
  def.filter.maskBits = m.mask_bits;
  def.filter.groupIndex = m.group_index;
  def.enableSensorEvents = m.sensor_events;
  def.enableContactEvents = m.contact_events;
  def.enableHitEvents = m.hit_events;
  const b3BodyId bid = body_id(body);
  b3ShapeId id = b3_nullShapeId;
  switch (s.kind) {
    case ShapeKind::sphere: {
      if (!(s.radius > 0) || !std::isfinite(s.radius)) { fail("sphere radius must be positive"); return {}; }
      const b3Sphere sphere{bv(s.center), s.radius};
      id = b3CreateSphereShape(bid, &def, &sphere);
      break;
    }
    case ShapeKind::capsule: {
      if (!(s.radius > 0) || !(s.length >= 0) || !std::isfinite(s.radius) || !std::isfinite(s.length)) {
        fail("capsule needs a positive radius and a non-negative length");
        return {};
      }
      const Vec3 axis = s.rotation.rotate(Vec3{0, 0, s.length * 0.5f});
      const b3Capsule capsule{bv(s.center - axis), bv(s.center + axis), s.radius};
      id = b3CreateCapsuleShape(bid, &def, &capsule);
      break;
    }
    case ShapeKind::box: {
      if (!(s.size.x > 0 && s.size.y > 0 && s.size.z > 0) || !finite_vec(s.size)) { fail("box size must be positive"); return {}; }
      const b3BoxHull box = b3MakeTransformedBoxHull(s.size.x * 0.5f, s.size.y * 0.5f, s.size.z * 0.5f, {bv(s.center), bq(s.rotation)});
      id = b3CreateHullShape(bid, &def, &box.base);
      break;
    }
    case ShapeKind::hull: {
      if (s.points.size < 4) { fail("a hull needs at least four points"); return {}; }
      std::vector<b3Vec3> pts;
      pts.reserve(s.points.size);
      for (const Vec3& p : s.points) {
        if (!finite_vec(p)) { fail("non-finite hull point"); return {}; }
        pts.push_back(bv(s.center + s.rotation.rotate(p)));
      }
      b3HullData* hull = b3CreateHull(pts.data(), static_cast<int>(pts.size()), B3_MAX_HULL_VERTICES);
      if (!hull) { fail("Box3D rejected the hull (flat, degenerate or too many features)"); return {}; }
      id = b3CreateHullShape(bid, &def, hull);
      b3DestroyHull(hull);
      break;
    }
    case ShapeKind::mesh: {
      // Triangle meshes collide only on static bodies (Box3D "Triangle Meshes").
      if (b3Body_GetType(bid) != b3_staticBody) { fail("triangle meshes need a static body"); return {}; }
      if (s.points.size < 3 || s.indices.size < 3 || s.indices.size % 3) { fail("a mesh needs vertices and whole triangles"); return {}; }
      std::vector<b3Vec3> verts;
      verts.reserve(s.points.size);
      for (const Vec3& p : s.points) {
        if (!finite_vec(p)) { fail("non-finite mesh vertex"); return {}; }
        verts.push_back(bv(s.center + s.rotation.rotate(p)));
      }
      std::vector<int32_t> idx;
      idx.reserve(s.indices.size);
      for (u32 i : s.indices) {
        if (i >= s.points.size) { fail("mesh index out of range"); return {}; }
        idx.push_back(static_cast<int32_t>(i));
      }
      b3MeshDef md{};
      md.vertices = verts.data();
      md.vertexCount = static_cast<int>(verts.size());
      md.indices = idx.data();
      md.triangleCount = static_cast<int>(idx.size() / 3);
      md.weldVertices = true;
      md.weldTolerance = 0.0005f;
      md.identifyEdges = true;  // no ghost collisions on internal edges
      b3MeshData* mesh = b3CreateMesh(&md, nullptr, 0);
      if (!mesh) { fail("Box3D rejected the mesh (degenerate triangles?)"); return {}; }
      id = b3CreateMeshShape(bid, &def, mesh, b3Vec3{1, 1, 1});
      if (B3_IS_NULL(id)) { b3DestroyMesh(mesh); break; }
      shape_meshes_[b3StoreShapeId(id)] = mesh;
      break;
    }
  }
  const Shape shape = shape_of(id);
  if (!shape.valid()) { fail("Box3D rejected the shape"); return {}; }
  shape_users_[shape.id] = m.user;
  // The contact law of the training simulator (Kern's patch of Box3D, kern/third_party/box3d: b3Shape_SetSoftContact).
  auto positive = [](f32 v) { return std::isfinite(v) && v > 0 ? v : 0.0f; };
  if (positive(m.soft_mass) > 0) b3Shape_SetSoftContact(id, m.soft_mass, positive(m.soft_stiffness), positive(m.soft_damping), m.soft_impedance);
  // Contact points of its own on flat ground (Kern's patch: b3Shape_SetContactPoints). Checked here:
  // every point finite and with a list of neighbours that ends inside the edges.
  if (s.kind == ShapeKind::hull && s.contact_points.size > 0) {
    const std::size_t n = s.contact_points.size, e = s.contact_edges.size;
    bool ok = s.contact_edge_start.size == n && e > 0 && s.contact_edges[e - 1] < 0 && std::isfinite(s.contact_spacing) && s.contact_spacing >= 0 && std::isfinite(s.contact_band) && s.contact_band >= 0;
    std::vector<b3Vec3> pts;
    pts.reserve(n);
    for (std::size_t i = 0; ok && i < n; ++i) {
      ok = finite_vec(s.contact_points[i]) && s.contact_edge_start[i] >= 0 && static_cast<std::size_t>(s.contact_edge_start[i]) < e;
      pts.push_back(bv(s.center + s.rotation.rotate(s.contact_points[i])));
    }
    for (std::size_t i = 0; ok && i < e; ++i) ok = s.contact_edges[i] < static_cast<i32>(n);
    if (!ok) { fail("contact points: every point needs its list of neighbours, ending with -1"); destroy_shape(shape); return {}; }
    b3Shape_SetContactPoints(id, pts.data(), static_cast<int>(n), s.contact_edge_start.data, s.contact_edges.data, static_cast<int>(e), s.contact_spacing, s.contact_band);
  }
  return shape;
}

Joint World::create_joint(const JointSettings& s) {
  if (!body_valid(s.body_a) || !body_valid(s.body_b)) { fail("joint needs two valid bodies"); return {}; }
  if (s.body_a == s.body_b) { fail("a joint cannot connect a body to itself"); return {}; }
  const b3WorldId w = world_id(world_);
  b3JointId id = b3_nullJointId;
  switch (s.type) {
    case JointType::revolute: {
      b3RevoluteJointDef d = b3DefaultRevoluteJointDef();
      fill_base(d.base, s);
      d.enableSpring = s.enable_spring;
      d.hertz = s.hertz;
      d.dampingRatio = s.damping_ratio;
      d.enableLimit = s.enable_limit;
      d.lowerAngle = min_of(s.lower, s.upper);
      d.upperAngle = max_of(s.lower, s.upper);
      d.enableMotor = s.enable_motor;
      d.motorSpeed = s.motor_speed;
      d.maxMotorTorque = max_of(0.0f, s.max_motor_torque);
      d.armature = std::isfinite(s.armature) ? max_of(0.0f, s.armature) : 0.0f;
      id = b3CreateRevoluteJoint(w, &d);
      break;
    }
    case JointType::distance: {
      b3DistanceJointDef d = b3DefaultDistanceJointDef();
      fill_base(d.base, s);
      d.length = max_of(0.001f, s.length);
      d.enableSpring = s.enable_spring;
      d.hertz = s.hertz;
      d.dampingRatio = s.damping_ratio;
      d.enableLimit = s.enable_limit;
      d.minLength = max_of(0.0f, s.lower);
      d.maxLength = max_of(d.minLength + 0.001f, s.upper);
      d.enableMotor = s.enable_motor;
      d.motorSpeed = s.motor_speed;
      d.maxMotorForce = max_of(0.0f, s.max_motor_force);
      id = b3CreateDistanceJoint(w, &d);
      break;
    }
    case JointType::prismatic: {
      b3PrismaticJointDef d = b3DefaultPrismaticJointDef();
      fill_base(d.base, s);
      d.enableSpring = s.enable_spring;
      d.hertz = s.hertz;
      d.dampingRatio = s.damping_ratio;
      d.enableLimit = s.enable_limit;
      d.lowerTranslation = min_of(s.lower, s.upper);
      d.upperTranslation = max_of(s.lower, s.upper);
      d.enableMotor = s.enable_motor;
      d.motorSpeed = s.motor_speed;
      d.maxMotorForce = max_of(0.0f, s.max_motor_force);
      id = b3CreatePrismaticJoint(w, &d);
      break;
    }
    case JointType::wheel: {
      b3WheelJointDef d = b3DefaultWheelJointDef();
      fill_base(d.base, s);
      d.enableSuspensionSpring = s.enable_spring;
      d.suspensionHertz = s.hertz;
      d.suspensionDampingRatio = s.damping_ratio;
      d.enableSuspensionLimit = s.enable_limit;
      d.lowerSuspensionLimit = min_of(s.lower, s.upper);
      d.upperSuspensionLimit = max_of(s.lower, s.upper);
      d.enableSpinMotor = s.enable_motor;
      d.spinSpeed = s.motor_speed;
      d.maxSpinTorque = max_of(0.0f, s.max_motor_torque);
      d.enableSteering = s.enable_steering;
      d.steeringHertz = max_of(0.0f, s.steering_hertz);
      d.steeringDampingRatio = max_of(0.0f, s.steering_damping_ratio);
      d.targetSteeringAngle = s.target_steering;
      d.maxSteeringTorque = max_of(0.0f, s.max_steering_torque);
      d.enableSteeringLimit = s.enable_steering_limit;
      d.lowerSteeringLimit = min_of(s.steering_lower, s.steering_upper);
      d.upperSteeringLimit = max_of(s.steering_lower, s.steering_upper);
      id = b3CreateWheelJoint(w, &d);
      break;
    }
    case JointType::weld: {
      b3WeldJointDef d = b3DefaultWeldJointDef();
      fill_base(d.base, s);
      d.linearHertz = max_of(0.0f, s.linear_hertz);
      d.angularHertz = max_of(0.0f, s.angular_hertz);
      d.linearDampingRatio = max_of(0.0f, s.linear_damping_ratio);
      d.angularDampingRatio = max_of(0.0f, s.angular_damping_ratio);
      id = b3CreateWeldJoint(w, &d);
      break;
    }
    case JointType::motor: {
      b3MotorJointDef d = b3DefaultMotorJointDef();
      fill_base(d.base, s);
      d.linearVelocity = bv(s.linear_velocity);
      d.angularVelocity = bv(s.angular_velocity);
      d.maxVelocityForce = max_of(0.0f, s.max_velocity_force);
      d.maxVelocityTorque = max_of(0.0f, s.max_velocity_torque);
      d.linearHertz = max_of(0.0f, s.linear_hertz);
      d.linearDampingRatio = max_of(0.0f, s.linear_damping_ratio);
      d.maxSpringForce = max_of(0.0f, s.max_spring_force);
      d.angularHertz = max_of(0.0f, s.angular_hertz);
      d.angularDampingRatio = max_of(0.0f, s.angular_damping_ratio);
      d.maxSpringTorque = max_of(0.0f, s.max_spring_torque);
      id = b3CreateMotorJoint(w, &d);
      break;
    }
    case JointType::spherical: {
      b3SphericalJointDef d = b3DefaultSphericalJointDef();
      fill_base(d.base, s);
      d.enableSpring = s.enable_spring;
      d.hertz = s.hertz;
      d.dampingRatio = s.damping_ratio;
      d.enableConeLimit = s.enable_limit;
      d.coneAngle = max_of(0.0f, s.upper);
      d.enableMotor = s.enable_motor;
      d.motorVelocity = bv(s.motor_velocity);
      d.maxMotorTorque = max_of(0.0f, s.max_motor_torque);
      id = b3CreateSphericalJoint(w, &d);
      break;
    }
    case JointType::parallel: {
      b3ParallelJointDef d = b3DefaultParallelJointDef();
      fill_base(d.base, s);
      d.hertz = max_of(0.0f, s.hertz);
      d.dampingRatio = max_of(0.0f, s.damping_ratio);
      d.maxTorque = max_of(0.0f, s.max_torque);
      id = b3CreateParallelJoint(w, &d);
      break;
    }
    case JointType::filter: {
      b3FilterJointDef d = b3DefaultFilterJointDef();
      d.base.bodyIdA = body_id(s.body_a);
      d.base.bodyIdB = body_id(s.body_b);
      id = b3CreateFilterJoint(w, &d);
      break;
    }
  }
  const Joint joint = joint_of(id);
  ++topology_;
  if (!joint.valid()) fail("Box3D rejected the joint");
  else if (s.type == JointType::revolute && std::isfinite(s.armature) && s.armature > 0) geared_[joint.id] = Geared{};
  return joint;
}

void World::destroy_joint(Joint joint, bool wake_bodies) {
  geared_.erase(joint.id);
  limbs_.erase(joint.id);
  ++topology_;
  if (joint_valid(joint)) b3DestroyJoint(joint_id(joint), wake_bodies);
}

bool World::joint_valid(Joint joint) const { return valid() && joint.valid() && b3Joint_IsValid(joint_id(joint)); }

void World::set_wheel_steering(Joint joint, f32 target) {
  if (!joint_valid(joint)) return;
  const b3JointId id = joint_id(joint);
  if (b3Joint_GetType(id) == b3_wheelJoint) b3WheelJoint_SetTargetSteeringAngle(id, target);
}

f32 World::wheel_steering(Joint joint) const {
  if (!joint_valid(joint)) return 0;
  const b3JointId id = joint_id(joint);
  return b3Joint_GetType(id) == b3_wheelJoint ? b3WheelJoint_GetSteeringAngle(id) : 0.0f;
}

f32 World::joint_angle(Joint joint) const {
  if (!joint_valid(joint)) return 0;
  const b3JointId id = joint_id(joint);
  return b3Joint_GetType(id) == b3_revoluteJoint ? b3RevoluteJoint_GetAngle(id) : 0.0f;
}

void World::set_joint_motor(Joint joint, bool enable, f32 speed, f32 max_force) {
  if (!joint_valid(joint)) return;
  const b3JointId id = joint_id(joint);
  switch (b3Joint_GetType(id)) {
    case b3_revoluteJoint:
      b3RevoluteJoint_EnableMotor(id, enable);
      b3RevoluteJoint_SetMotorSpeed(id, speed);
      b3RevoluteJoint_SetMaxMotorTorque(id, max_force);
      break;
    case b3_prismaticJoint:
      b3PrismaticJoint_EnableMotor(id, enable);
      b3PrismaticJoint_SetMotorSpeed(id, speed);
      b3PrismaticJoint_SetMaxMotorForce(id, max_force);
      break;
    case b3_distanceJoint:
      b3DistanceJoint_EnableMotor(id, enable);
      b3DistanceJoint_SetMotorSpeed(id, speed);
      b3DistanceJoint_SetMaxMotorForce(id, max_force);
      break;
    case b3_sphericalJoint:
      b3SphericalJoint_EnableMotor(id, enable);
      b3SphericalJoint_SetMaxMotorTorque(id, max_force);
      break;
    default: break;
  }
  b3Joint_WakeBodies(id);
}

namespace {
b3Vec3 hinge_axis(b3JointId id);
}

void World::step(f32 dt, i32 substeps) {
  contact_begin_.clear();
  contact_end_.clear();
  sensor_begin_.clear();
  sensor_end_.clear();
  hits_.clear();
  joint_events_.clear();
  if (!valid() || !(dt > 0) || !std::isfinite(dt)) return;
  for (auto it = geared_.begin(); it != geared_.end();) {
    const b3JointId id = b3LoadJointId(it->first);
    if (!b3Joint_IsValid(id)) { it = geared_.erase(it); continue; }   // (went with one of its bodies)
    it->second.angle = b3RevoluteJoint_GetAngle(id);
    ++it;
  }
  b3World_Step(world_id(world_), dt, std::clamp(substeps, 1, 64));
  ++steps_;
  last_substep_dt_ = dt / static_cast<f32>(std::clamp(substeps, 1, 64));
  for (auto& g : geared_) {
    const b3JointId id = b3LoadJointId(g.first);
    if (!b3Joint_IsValid(id)) continue;
    f32 turned = b3RevoluteJoint_GetAngle(id) - g.second.angle;
    if (turned > 3.14159265f) turned -= 6.28318531f;
    if (turned < -3.14159265f) turned += 6.28318531f;
    g.second.speed = turned / dt;
    g.second.stepped = true;
  }
  // joint_inertial_torque: what the step did to the momentum of each body beyond an asked joint,
  // then each joint's sum about its hinge as it stands now.
  for (auto it = limbs_.begin(); it != limbs_.end();) {
    if (!b3Joint_IsValid(b3LoadJointId(it->first))) { it = limbs_.erase(it); continue; }
    if (it->second.topology != topology_) {
      find_limb(it->first, it->second);
      it->second.steps = 0;
    }
    for (u64 b : it->second.bodies) momenta_.try_emplace(b);
    ++it;
  }
  for (auto it = momenta_.begin(); it != momenta_.end();) {
    const b3BodyId id = b3LoadBodyId(it->first);
    if (!b3Body_IsValid(id)) { it = momenta_.erase(it); continue; }
    Momentum& m = it->second;
    const f32 mass = b3Body_GetMass(id);
    const b3Vec3 v = b3Body_GetLinearVelocity(id);
    const b3Matrix3 r = b3MakeMatrixFromQuat(b3Body_GetRotation(id));
    const b3Vec3 l = b3MulMV(r, b3MulMV(b3Body_GetLocalRotationalInertia(id), b3MulMV(b3Transpose(r), b3Body_GetAngularVelocity(id))));
    const f32 nv[3] = {v.x, v.y, v.z}, nl[3] = {l.x, l.y, l.z};
    for (int k = 0; k < 3; ++k) {
      m.force[k] = m.steps > 0 ? mass * (nv[k] - m.v[k]) / dt : 0.0f;
      m.torque[k] = m.steps > 0 ? (nl[k] - m.l[k]) / dt : 0.0f;
      m.v[k] = nv[k];
      m.l[k] = nl[k];
    }
    ++m.steps;
    ++it;
  }
  for (auto& entry : limbs_) {
    Limb& limb = entry.second;
    const b3JointId id = b3LoadJointId(entry.first);
    const b3Vec3 axis = hinge_axis(id);
    const b3BodyId a = b3Joint_GetBodyA(id);
    const b3Vec3 hinge = b3Add(b3Body_GetPosition(a), b3RotateVector(b3Body_GetRotation(a), b3Joint_GetLocalFrameA(id).p));
    bool known = limb.steps > 0;
    f32 sum = 0;
    for (u64 b : limb.bodies) {
      const auto m = momenta_.find(b);
      if (m == momenta_.end() || m->second.steps < 2) { known = false; continue; }
      const b3Vec3 arm = b3Sub(b3Body_GetWorldCenter(b3LoadBodyId(b)), hinge);
      const b3Vec3 force = {m->second.force[0], m->second.force[1], m->second.force[2]};
      const b3Vec3 torque = {m->second.torque[0], m->second.torque[1], m->second.torque[2]};
      sum += b3Dot(axis, b3Add(b3Cross(arm, force), torque));
    }
    const auto g = geared_.find(entry.first);
    // (the rotor's speed: with gear play its own, else the joint's)
    const f32 speed = g != geared_.end() && g->second.play ? b3RevoluteJoint_GetRotorSpeed(id)
                      : g != geared_.end() && g->second.stepped ? g->second.speed
                      : b3Dot(axis, b3Sub(b3Body_GetAngularVelocity(b3Joint_GetBodyB(id)), b3Body_GetAngularVelocity(a)));
    limb.torque = known ? limb.side * sum + b3RevoluteJoint_GetArmature(id) * (speed - limb.speed) / dt : 0.0f;
    limb.speed = speed;
    ++limb.steps;
  }
  const b3ContactEvents ce = b3World_GetContactEvents(world_id(world_));
  for (int i = 0; i < ce.beginCount; ++i) {
    const b3ContactBeginTouchEvent& e = ce.beginEvents[i];
    contact_begin_.push_back({shape_of(e.shapeIdA), shape_of(e.shapeIdB), shape_body_checked(e.shapeIdA), shape_body_checked(e.shapeIdB)});
  }
  for (int i = 0; i < ce.endCount; ++i) {
    const b3ContactEndTouchEvent& e = ce.endEvents[i];
    contact_end_.push_back({shape_of(e.shapeIdA), shape_of(e.shapeIdB), shape_body_checked(e.shapeIdA), shape_body_checked(e.shapeIdB)});
  }
  for (int i = 0; i < ce.hitCount; ++i) {
    const b3ContactHitEvent& e = ce.hitEvents[i];
    hits_.push_back({shape_of(e.shapeIdA), shape_of(e.shapeIdB), shape_body_checked(e.shapeIdA), shape_body_checked(e.shapeIdB),
                     kv(e.point), kv(e.normal), e.approachSpeed});
  }
  const b3JointEvents je = b3World_GetJointEvents(world_id(world_));
  for (int i = 0; i < je.count; ++i) joint_events_.push_back(joint_of(je.jointEvents[i].jointId));
  const b3SensorEvents se = b3World_GetSensorEvents(world_id(world_));
  for (int i = 0; i < se.beginCount; ++i) {
    const b3SensorBeginTouchEvent& e = se.beginEvents[i];
    sensor_begin_.push_back({shape_of(e.sensorShapeId), shape_of(e.visitorShapeId), shape_body_checked(e.sensorShapeId),
                             shape_body_checked(e.visitorShapeId)});
  }
  for (int i = 0; i < se.endCount; ++i) {
    const b3SensorEndTouchEvent& e = se.endEvents[i];
    sensor_end_.push_back({shape_of(e.sensorShapeId), shape_of(e.visitorShapeId), shape_body_checked(e.sensorShapeId),
                           shape_body_checked(e.visitorShapeId)});
  }
}

Pose World::pose(Body body) const {
  if (!body_valid(body)) return {};
  const b3WorldTransform t = b3Body_GetTransform(body_id(body));
  return {kv(t.p), kq(t.q)};
}

void World::set_pose(Body body, const Pose& p) {
  if (body_valid(body) && finite_vec(p.position) && finite_quat(p.rotation)) b3Body_SetTransform(body_id(body), bv(p.position), bq(p.rotation));
}

void World::set_body_type(Body body, BodyType type) {
  if (!body_valid(body)) return;
  b3Body_SetType(body_id(body), type == BodyType::dynamic ? b3_dynamicBody : type == BodyType::kinematic ? b3_kinematicBody : b3_staticBody);
}

void World::set_target_pose(Body body, const Pose& target, f32 dt) {
  if (body_valid(body) && finite_vec(target.position) && dt > 0) b3Body_SetTargetTransform(body_id(body), bt(target), dt, true);
}

Vec3 World::center(Body body) const {
  if (!body_valid(body)) return {};
  return kv(b3Body_GetWorldCenter(body_id(body)));
}
Vec3 World::linear_velocity(Body body) const { return body_valid(body) ? kv(b3Body_GetLinearVelocity(body_id(body))) : Vec3{}; }
Vec3 World::angular_velocity(Body body) const { return body_valid(body) ? kv(b3Body_GetAngularVelocity(body_id(body))) : Vec3{}; }
void World::set_linear_velocity(Body body, Vec3 v) { if (body_valid(body) && finite_vec(v)) b3Body_SetLinearVelocity(body_id(body), bv(v)); }
void World::set_angular_velocity(Body body, Vec3 w) { if (body_valid(body) && finite_vec(w)) b3Body_SetAngularVelocity(body_id(body), bv(w)); }
void World::apply_force(Body body, Vec3 f, Vec3 p) { if (body_valid(body) && finite_vec(f) && finite_vec(p)) b3Body_ApplyForce(body_id(body), bv(f), bv(p), true); }
void World::apply_force_to_center(Body body, Vec3 f) { if (body_valid(body) && finite_vec(f)) b3Body_ApplyForceToCenter(body_id(body), bv(f), true); }
void World::apply_torque(Body body, Vec3 t) { if (body_valid(body) && finite_vec(t)) b3Body_ApplyTorque(body_id(body), bv(t), true); }
void World::apply_linear_impulse(Body body, Vec3 i, Vec3 p) {
  if (body_valid(body) && finite_vec(i) && finite_vec(p)) b3Body_ApplyLinearImpulse(body_id(body), bv(i), bv(p), true);
}
void World::apply_linear_impulse_to_center(Body body, Vec3 i) { if (body_valid(body) && finite_vec(i)) b3Body_ApplyLinearImpulseToCenter(body_id(body), bv(i), true); }
void World::apply_angular_impulse(Body body, Vec3 i) { if (body_valid(body) && finite_vec(i)) b3Body_ApplyAngularImpulse(body_id(body), bv(i), true); }
void World::set_awake(Body body, bool a) { if (body_valid(body)) b3Body_SetAwake(body_id(body), a); }
bool World::awake(Body body) const { return body_valid(body) && b3Body_IsAwake(body_id(body)); }
f32 World::mass(Body body) const { return body_valid(body) ? b3Body_GetMass(body_id(body)) : 0.0f; }
BodyType World::body_type(Body body) const {
  if (!body_valid(body)) return BodyType::fixed;
  const b3BodyType t = b3Body_GetType(body_id(body));
  return t == b3_staticBody ? BodyType::fixed : t == b3_kinematicBody ? BodyType::kinematic : BodyType::dynamic;
}
void World::body_masks(Body body, std::vector<u64>& out) const {
  out.clear();
  if (!body_valid(body)) return;
  const b3BodyId id = body_id(body);
  std::vector<b3ShapeId> shapes(static_cast<std::size_t>(std::max(0, b3Body_GetShapeCount(id))));
  const int n = shapes.empty() ? 0 : b3Body_GetShapes(id, shapes.data(), static_cast<int>(shapes.size()));
  for (int i = 0; i < n; ++i) out.push_back(b3Shape_GetFilter(shapes[static_cast<std::size_t>(i)]).maskBits);
}
void World::set_body_masks(Body body, Span<const u64> masks) {
  if (!body_valid(body) || masks.size == 0) return;
  const b3BodyId id = body_id(body);
  std::vector<b3ShapeId> shapes(static_cast<std::size_t>(std::max(0, b3Body_GetShapeCount(id))));
  const int n = shapes.empty() ? 0 : b3Body_GetShapes(id, shapes.data(), static_cast<int>(shapes.size()));
  for (int i = 0; i < n; ++i) {
    b3Filter f = b3Shape_GetFilter(shapes[static_cast<std::size_t>(i)]);
    f.maskBits = masks[std::min(static_cast<std::size_t>(i), masks.size - 1)];
    b3Shape_SetFilter(shapes[static_cast<std::size_t>(i)], f, true);
  }
}
Vec3 World::local_point(Body body, Vec3 p) const { return body_valid(body) ? kv(b3Body_GetLocalPoint(body_id(body), bv(p))) : p; }
Vec3 World::world_point(Body body, Vec3 p) const { return body_valid(body) ? kv(b3Body_GetWorldPoint(body_id(body), bv(p))) : p; }
Vec3 World::world_vector(Body body, Vec3 v) const { return body_valid(body) ? kv(b3Body_GetWorldVector(body_id(body), bv(v))) : v; }
u64 World::body_user(Body body) const {
  const auto it = body_users_.find(body.id);
  return it == body_users_.end() ? 0 : it->second;
}
u64 World::shape_user(Shape shape) const {
  const auto it = shape_users_.find(shape.id);
  return it == shape_users_.end() ? 0 : it->second;
}
Body World::shape_body(Shape shape) const { return valid() && shape.valid() ? shape_body_checked(shape_id(shape)) : Body{}; }

void World::set_motion_locks(Body body, const MotionLocks& l) {
  if (!body_valid(body)) return;
  const b3BodyId id = body_id(body);
  // Box3D locks motion with a joint to a fixed body (b3MotionLockJoint): translation per axis of
  // the joint's frame, rotation to that frame's z axis; and a body flag stops all rotation.
  if (const auto it = motion_locks_.find(body.id); it != motion_locks_.end()) {
    const b3JointId old = b3LoadJointId(it->second);
    if (b3Joint_IsValid(old)) b3DestroyJoint(old, true);
    motion_locks_.erase(it);
  }
  const int turning_locked = (l.angular[0] ? 1 : 0) + (l.angular[1] ? 1 : 0) + (l.angular[2] ? 1 : 0);
  b3Body_SetFixedRotation(id, turning_locked == 3);
  const bool one_axis = turning_locked == 2;  // (one locked axis alone is not a lock Box3D has: physics.h)
  if (!one_axis && !l.linear[0] && !l.linear[1] && !l.linear[2]) return;
  if (!lock_anchor_) {
    b3BodyDef anchor = b3DefaultBodyDef();
    anchor.type = b3_staticBody;
    lock_anchor_ = b3StoreBodyId(b3CreateBody(world_id(world_), &anchor));
  }
  // The frame's axes are the world's, turned so that its z is the axis the body may turn about.
  const int free_axis = one_axis ? (!l.angular[0] ? 0 : !l.angular[1] ? 1 : 2) : 2;
  const int x_axis = (free_axis + 1) % 3, y_axis = (free_axis + 2) % 3;
  b3Matrix3 m{};
  const b3Vec3 unit[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
  m.cx = unit[x_axis];
  m.cy = unit[y_axis];
  m.cz = unit[free_axis];
  const b3Quat q = b3MakeQuatFromMatrix(&m);
  const b3WorldTransform at = b3Body_GetTransform(id);
  b3MotionLockJointDef def = b3DefaultMotionLockJointDef();
  def.base.bodyIdA = b3LoadBodyId(lock_anchor_);
  def.base.bodyIdB = id;
  def.base.localFrameA.p = b3Body_GetLocalPoint(def.base.bodyIdA, at.p);
  def.base.localFrameA.q = q;
  def.base.localFrameB.q = b3InvMulQuat(at.q, q);  // the pose it has now is the pose it keeps
  def.base.collideConnected = true;
  def.lockLinearX = l.linear[x_axis];
  def.lockLinearY = l.linear[y_axis];
  def.lockLinearZ = l.linear[free_axis];
  def.lockAngularXY = one_axis;
  if (l.hertz > 0 && std::isfinite(l.hertz)) def.base.constraintHertz = l.hertz;
  const b3JointId joint = b3CreateMotionLockJoint(world_id(world_), &def);
  if (!B3_IS_NULL(joint)) motion_locks_[body.id] = b3StoreJointId(joint);
}

void World::set_mass(Body body, f32 mass) {
  if (!body_valid(body) || !(mass > 0) || !std::isfinite(mass)) return;
  b3MassData d = b3Body_GetMassData(body_id(body));
  if (!(d.mass > 0)) return;
  const f32 k = mass / d.mass;
  d.mass = mass;
  d.inertia.cx = b3MulSV(k, d.inertia.cx);
  d.inertia.cy = b3MulSV(k, d.inertia.cy);
  d.inertia.cz = b3MulSV(k, d.inertia.cz);
  b3Body_SetMassData(body_id(body), d);
}

void World::set_mass_data(Body body, f32 mass, Vec3 center, const f32 inertia[6]) {
  if (!body_valid(body) || !(mass > 0) || !std::isfinite(mass)) return;
  for (int i = 0; i < 6; ++i)
    if (!std::isfinite(inertia[i])) return;
  if (!(inertia[0] > 0 && inertia[1] > 0 && inertia[2] > 0)) return;
  b3MassData d{};
  d.mass = mass;
  d.center = bv(center);
  d.inertia.cx = {inertia[0], inertia[3], inertia[4]};
  d.inertia.cy = {inertia[3], inertia[1], inertia[5]};
  d.inertia.cz = {inertia[4], inertia[5], inertia[2]};
  b3Body_SetMassData(body_id(body), d);
}

bool World::mass_data(Body body, f32& mass, Vec3& center, f32 inertia[6]) const {
  if (!body_valid(body)) return false;
  const b3MassData d = b3Body_GetMassData(body_id(body));
  mass = d.mass;
  center = kv(d.center);
  inertia[0] = d.inertia.cx.x; inertia[1] = d.inertia.cy.y; inertia[2] = d.inertia.cz.z;
  inertia[3] = d.inertia.cx.y; inertia[4] = d.inertia.cx.z; inertia[5] = d.inertia.cy.z;
  return true;
}

namespace {

/// World-space inverse inertia of a body (zero for static and kinematic bodies).
b3Matrix3 world_inverse_inertia(b3BodyId id) {
  if (b3Body_GetType(id) != b3_dynamicBody) return b3Mat3_zero;
  const b3MassData d = b3Body_GetMassData(id);
  if (b3Det(d.inertia) <= 0) return b3Mat3_zero;
  const b3Matrix3 r = b3MakeMatrixFromQuat(b3Body_GetRotation(id));
  return b3MulMM(r, b3MulMM(b3InvertMatrix(d.inertia), b3Transpose(r)));
}

/// The hinge axis of a revolute joint in world space: frame A's z axis.
b3Vec3 hinge_axis(b3JointId id) {
  return b3RotateVector(b3MulQuat(b3Body_GetRotation(b3Joint_GetBodyA(id)), b3Joint_GetLocalFrameA(id).q), b3Vec3_axisZ);
}

}  // namespace

void World::apply_joint_torque(Joint joint, f32 torque) {
  if (!joint_valid(joint) || !std::isfinite(torque)) return;
  const b3JointId id = joint_id(joint);
  if (b3Joint_GetType(id) != b3_revoluteJoint) return;
  const b3Vec3 t = b3MulSV(torque, hinge_axis(id));
  const b3BodyId a = b3Joint_GetBodyA(id), b = b3Joint_GetBodyB(id);
  if (b3Body_GetType(b) == b3_dynamicBody) b3Body_ApplyTorque(b, t, true);
  if (b3Body_GetType(a) == b3_dynamicBody) b3Body_ApplyTorque(a, b3Neg(t), true);
}

f32 World::joint_motor_torque(Joint joint) const {
  if (!joint_valid(joint)) return 0;
  const b3JointId id = joint_id(joint);
  return b3Joint_GetType(id) == b3_revoluteJoint ? b3RevoluteJoint_GetStepMotorTorque(id) : 0.0f;
}

void World::set_joint_friction(Joint joint, f32 torque, f32 rate, f32 softness) {
  if (!joint_valid(joint) || !std::isfinite(torque) || !std::isfinite(rate) || !std::isfinite(softness)) return;
  const b3JointId id = joint_id(joint);
  if (b3Joint_GetType(id) != b3_revoluteJoint) return;
  b3RevoluteJoint_SetFrictionLoss(id, std::max(0.0f, torque), std::max(0.0f, rate), std::max(0.0f, softness));
}

void World::set_joint_drive(Joint joint, f32 torque, f32 damping) {
  if (!joint_valid(joint) || !std::isfinite(torque) || !std::isfinite(damping)) return;
  const b3JointId id = joint_id(joint);
  if (b3Joint_GetType(id) != b3_revoluteJoint || !(b3RevoluteJoint_GetArmature(id) > 0)) return;
  b3RevoluteJoint_SetRotorDrive(id, torque, std::max(0.0f, damping));
}

f32 World::joint_rotor_speed(Joint joint) const {
  if (!joint_valid(joint)) return 0;
  const b3JointId id = joint_id(joint);
  return b3Joint_GetType(id) == b3_revoluteJoint ? b3RevoluteJoint_GetRotorSpeed(id) : 0.0f;
}

void World::set_joint_play(Joint joint, const JointPlay& play) {
  if (!joint_valid(joint)) return;
  const b3JointId id = joint_id(joint);
  if (b3Joint_GetType(id) != b3_revoluteJoint || !(b3RevoluteJoint_GetArmature(id) > 0)) { fail("gear play needs a revolute joint with an armature"); return; }
  bool ok = std::isfinite(play.lower) && std::isfinite(play.upper) && play.lower <= play.upper;
  const f32 numbers[5] = {play.armature, play.damping, play.stiffness, play.rate, play.softness};
  for (f32 v : numbers) ok = ok && std::isfinite(v) && v >= 0;
  for (f32 v : play.impedance) ok = ok && std::isfinite(v);
  const bool some = ok && play.upper > play.lower;
  if (!ok || (some && !(play.armature > 0 && play.softness > 0))) { fail("gear play: a range, an inertia and a softness above zero"); return; }
  b3RevoluteJoint_SetPlay(id, play.lower, play.upper, play.armature, play.damping, play.stiffness, play.rate, play.impedance, play.softness);
  if (const auto g = geared_.find(joint.id); g != geared_.end()) g->second.play = some;
}

void World::set_joint_soft_limit(Joint joint, const JointSoftLimit& limit) {
  if (!joint_valid(joint)) return;
  const b3JointId id = joint_id(joint);
  if (b3Joint_GetType(id) != b3_revoluteJoint || !(b3RevoluteJoint_GetArmature(id) > 0)) { fail("a soft limit needs a revolute joint with an armature"); return; }
  bool ok = true;
  const f32 numbers[3] = {limit.stiffness, limit.rate, limit.softness};
  for (f32 v : numbers) ok = ok && std::isfinite(v) && v >= 0;
  for (f32 v : limit.impedance) ok = ok && std::isfinite(v);
  // (the impedance d as MuJoCo takes it: between 0 and 1 - the row's softness is (1 - d) / d x softness)
  ok = ok && limit.impedance[0] > 0 && limit.impedance[0] < 1 && limit.impedance[1] > 0 && limit.impedance[1] < 1;
  if (!ok) { fail("soft limit: stiffness, rate and softness not below zero, an impedance between 0 and 1"); return; }
  b3RevoluteJoint_SetSoftLimit(id, limit.stiffness, limit.rate, limit.impedance, limit.softness);
}

f32 World::joint_limit_torque(Joint joint) const {
  if (!joint_valid(joint)) return 0;
  const b3JointId id = joint_id(joint);
  return b3Joint_GetType(id) == b3_revoluteJoint ? b3RevoluteJoint_GetSoftLimitTorque(id) : 0.0f;
}

bool World::joint_has_play(Joint joint) const {
  const auto g = geared_.find(joint.id);
  return g != geared_.end() && g->second.play;
}

f32 World::joint_play_angle(Joint joint) const {
  if (!joint_valid(joint)) return 0;
  const b3JointId id = joint_id(joint);
  return b3Joint_GetType(id) == b3_revoluteJoint ? b3RevoluteJoint_GetPlayAngle(id) : 0.0f;
}

f32 World::joint_friction_torque(Joint joint) const {
  if (!joint_valid(joint)) return 0;
  const b3JointId id = joint_id(joint);
  return b3Joint_GetType(id) == b3_revoluteJoint ? b3RevoluteJoint_GetFrictionTorque(id) : 0.0f;
}

f32 World::joint_axial_inertia(Joint joint) const {
  if (!joint_valid(joint)) return 0;
  const b3JointId id = joint_id(joint);
  if (b3Joint_GetType(id) != b3_revoluteJoint) return 0;
  const b3Vec3 a = hinge_axis(id);
  const b3Matrix3 inv = b3AddMM(world_inverse_inertia(b3Joint_GetBodyA(id)), world_inverse_inertia(b3Joint_GetBodyB(id)));
  const f32 k = b3Dot(a, b3MulMV(inv, a));
  return (k > 0 ? 1 / k : 0.0f) + b3RevoluteJoint_GetArmature(id);
}

void World::find_limb(u64 joint, Limb& limb) const {
  // The two sides of the joint: every body reached from A, and from B, without crossing the joint
  // (and without passing through a body that does not move).
  const b3JointId id = b3LoadJointId(joint);
  std::vector<u64> side[2];
  bool held[2] = {false, false};
  f32 mass[2] = {0, 0};
  for (int s = 0; s < 2; ++s) {
    std::vector<b3BodyId> open{s == 0 ? b3Joint_GetBodyA(id) : b3Joint_GetBodyB(id)};
    std::vector<u64> seen{b3StoreBodyId(open[0])};
    while (!open.empty()) {
      const b3BodyId body = open.back();
      open.pop_back();
      if (b3Body_GetType(body) != b3_dynamicBody) { held[s] = true; continue; }
      side[s].push_back(b3StoreBodyId(body));
      mass[s] += b3Body_GetMass(body);
      std::vector<b3JointId> joints(static_cast<std::size_t>(b3Body_GetJointCount(body)));
      const int count = b3Body_GetJoints(body, joints.data(), static_cast<int>(joints.size()));
      for (int k = 0; k < count; ++k) {
        if (B3_ID_EQUALS(joints[static_cast<std::size_t>(k)], id)) continue;
        if (b3Joint_GetType(joints[static_cast<std::size_t>(k)]) == b3_filterJoint) continue;  // (carries nothing: only switches a collision off)
        const b3BodyId ja = b3Joint_GetBodyA(joints[static_cast<std::size_t>(k)]), jb = b3Joint_GetBodyB(joints[static_cast<std::size_t>(k)]);
        const b3BodyId other = B3_ID_EQUALS(ja, body) ? jb : ja;
        const u64 key = b3StoreBodyId(other);
        if (std::find(seen.begin(), seen.end(), key) != seen.end()) continue;
        seen.push_back(key);
        open.push_back(other);
      }
    }
  }
  // Beyond the joint: the side nothing holds; of two free sides the lighter one. (Two sides that
  // meet again - a loop - or are both held: body B alone, the joint's own far body.)
  bool loop = false;
  for (u64 b : side[1]) loop = loop || std::find(side[0].begin(), side[0].end(), b) != side[0].end();
  int far = 1;
  if (loop || (held[0] && held[1])) {
    side[1].assign(1, b3StoreBodyId(b3Joint_GetBodyB(id)));
    if (b3Body_GetType(b3Joint_GetBodyB(id)) != b3_dynamicBody) side[1].clear();
  } else if (held[1] != held[0]) {
    far = held[1] ? 0 : 1;
  } else {
    far = mass[0] < mass[1] ? 0 : 1;
  }
  limb.bodies = side[far];
  limb.side = far == 1 ? 1.0f : -1.0f;
  limb.topology = topology_;
}

f32 World::joint_inertial_torque(Joint joint) {
  if (!joint_valid(joint) || b3Joint_GetType(joint_id(joint)) != b3_revoluteJoint) return 0;
  const auto it = limbs_.find(joint.id);
  if (it != limbs_.end()) return it->second.steps > 1 ? it->second.torque : 0.0f;
  limbs_.try_emplace(joint.id);   // (found at the next step, known from the one after)
  return 0;
}

void World::set_joint_armature(Joint joint, f32 armature) {
  if (!joint_valid(joint) || !std::isfinite(armature) || armature < 0) return;
  const b3JointId id = joint_id(joint);
  if (b3Joint_GetType(id) != b3_revoluteJoint) return;
  b3RevoluteJoint_SetArmature(id, armature);
  if (armature > 0) geared_.try_emplace(joint.id);
  else geared_.erase(joint.id);
}

void World::restart_joint(Joint joint) {
  if (!joint_valid(joint)) return;
  const b3JointId id = joint_id(joint);
  if (b3Joint_GetType(id) != b3_revoluteJoint) return;
  // (Box3D starts a rotor - its speed from the bodies - when an armature is set on a joint that had none)
  if (const f32 armature = b3RevoluteJoint_GetArmature(id); armature > 0) {
    b3RevoluteJoint_SetArmature(id, 0);
    b3RevoluteJoint_SetArmature(id, armature);
  }
  if (const auto g = geared_.find(joint.id); g != geared_.end()) g->second.stepped = false;
}

f32 World::joint_armature(Joint joint) const {
  if (!joint_valid(joint)) return 0;
  const b3JointId id = joint_id(joint);
  return b3Joint_GetType(id) == b3_revoluteJoint ? b3RevoluteJoint_GetArmature(id) : 0.0f;
}

f32 World::joint_speed(Joint joint) const {
  if (!joint_valid(joint)) return 0;
  const b3JointId id = joint_id(joint);
  if (b3Joint_GetType(id) != b3_revoluteJoint) return 0;
  if (const auto it = geared_.find(joint.id); it != geared_.end() && it->second.stepped) return it->second.speed;
  const b3Vec3 w = b3Sub(b3Body_GetAngularVelocity(b3Joint_GetBodyB(id)), b3Body_GetAngularVelocity(b3Joint_GetBodyA(id)));
  return b3Dot(w, hinge_axis(id));
}

f32 World::hinge_lever(Joint joint, Vec3 point) const {
  if (!joint_valid(joint)) return 0;
  const b3JointId id = joint_id(joint);
  if (b3Joint_GetType(id) != b3_revoluteJoint) return 0;
  const b3BodyId a = b3Joint_GetBodyA(id);
  const b3Vec3 on_axis = b3Add(b3Body_GetPosition(a), b3RotateVector(b3Body_GetRotation(a), b3Joint_GetLocalFrameA(id).p));
  const b3Vec3 axis = hinge_axis(id);
  const b3Vec3 d = b3Sub(b3Vec3{point.x, point.y, point.z}, on_axis);
  return b3Length(b3Sub(d, b3MulSV(b3Dot(d, axis), axis)));
}

void World::set_joint_spring(Joint joint, f32 target, f32 stiffness, f32 damping) {
  if (!joint_valid(joint)) return;
  const b3JointId id = joint_id(joint);
  if (b3Joint_GetType(id) != b3_revoluteJoint) return;
  if (!(stiffness > 0) || !std::isfinite(stiffness) || !std::isfinite(target)) {
    b3RevoluteJoint_EnableSpring(id, false);
    return;
  }
  // Box3D's soft spring: k = m * w^2, c = 2 * m * zeta * w with m the axial effective mass
  // 1 / (a . (invI_A + invI_B) a) + the joint's armature, the mass revolute_joint.c solves the row with.
  const b3Vec3 a = hinge_axis(id);
  const b3Matrix3 inv = b3AddMM(world_inverse_inertia(b3Joint_GetBodyA(id)), world_inverse_inertia(b3Joint_GetBodyB(id)));
  const f32 k = b3Dot(a, b3MulMV(inv, a));
  if (!(k > 0)) { b3RevoluteJoint_EnableSpring(id, false); return; }
  const f32 m = 1 / k + b3RevoluteJoint_GetArmature(id);  // (the spring moves link and rotor together)
  const f32 omega = std::sqrt(stiffness / m);
  b3RevoluteJoint_SetSpringHertz(id, omega / (2 * 3.14159265358979f));
  b3RevoluteJoint_SetSpringDampingRatio(id, max_of(0.0f, damping) / (2 * m * omega));
  b3RevoluteJoint_SetTargetAngle(id, clamp(target, -3.14159265f, 3.14159265f));  // Box3D asserts |target| <= pi
  b3RevoluteJoint_EnableSpring(id, true);
}

void World::set_joint_thresholds(Joint joint, f32 force, f32 torque) {
  if (!joint_valid(joint)) return;
  // Box3D reports a joint when it exceeds the threshold; FLT_MAX disables it.
  b3Joint_SetForceThreshold(joint_id(joint), force > 0 && std::isfinite(force) ? force : FLT_MAX);
  b3Joint_SetTorqueThreshold(joint_id(joint), torque > 0 && std::isfinite(torque) ? torque : FLT_MAX);
}

Vec3 World::joint_force(Joint joint) const { return joint_valid(joint) ? kv(b3Joint_GetConstraintForce(joint_id(joint))) : Vec3{}; }
Vec3 World::joint_torque(Joint joint) const { return joint_valid(joint) ? kv(b3Joint_GetConstraintTorque(joint_id(joint))) : Vec3{}; }

void World::contact_points(Body body, std::vector<ContactPoint>& out) const {
  if (!body_valid(body)) return;
  const b3BodyId id = body_id(body);
  const int capacity = b3Body_GetContactCapacity(id);
  if (capacity <= 0) return;
  std::vector<b3ContactData> data(static_cast<std::size_t>(capacity));
  const int n = b3Body_GetContactData(id, data.data(), capacity);
  for (int i = 0; i < n; ++i) {
    const b3ContactData& c = data[static_cast<std::size_t>(i)];
    if (!b3Shape_IsValid(c.shapeIdA)) continue;
    const b3Pos center = b3Body_GetWorldCenter(b3Shape_GetBody(c.shapeIdA));
    for (int m = 0; m < c.manifoldCount; ++m) {
      const b3Manifold& man = c.manifolds[m];
      for (int p = 0; p < man.pointCount; ++p) {
        const b3ManifoldPoint& mp = man.points[p];
        out.push_back({{static_cast<f32>(center.x) + mp.anchorA.x, static_cast<f32>(center.y) + mp.anchorA.y, static_cast<f32>(center.z) + mp.anchorA.z},
                       kv(man.normal), mp.separation, mp.normalImpulse, mp.totalNormalImpulse});
      }
    }
  }
}

void World::touching(Body body, std::vector<std::pair<Body, f32>>& out) const { touching_of(body, ~0ull, out); }

void World::touching_of(Body body, u64 category, std::vector<std::pair<Body, f32>>& out) const {
  if (!body_valid(body)) return;
  const b3BodyId id = body_id(body);
  const int capacity = b3Body_GetContactCapacity(id);
  if (capacity <= 0) return;
  std::vector<b3ContactData> data(static_cast<std::size_t>(capacity));
  const int n = b3Body_GetContactData(id, data.data(), capacity);
  for (int i = 0; i < n; ++i) {
    const b3ContactData& c = data[static_cast<std::size_t>(i)];
    if (!b3Shape_IsValid(c.shapeIdA) || !b3Shape_IsValid(c.shapeIdB)) continue;
    if (!(b3Shape_GetFilter(c.shapeIdA).categoryBits & category) || !(b3Shape_GetFilter(c.shapeIdB).categoryBits & category)) continue;
    f32 impulse = 0;
    int points = 0;
    for (int m = 0; m < c.manifoldCount; ++m)
      for (int p = 0; p < c.manifolds[m].pointCount; ++p, ++points) impulse += c.manifolds[m].points[p].normalImpulse;
    if (!points) continue;
    const Body a = body_of(b3Shape_GetBody(c.shapeIdA)), b = body_of(b3Shape_GetBody(c.shapeIdB));
    out.push_back({a == body ? b : a, impulse});
  }
}

Vec3 World::contact_force(Body body, Span<const Body> ignore) const { return contact_force_of(body, ~0ull, ignore); }

Vec3 World::contact_force_of(Body body, u64 category, Span<const Body> ignore) const {
  Vec3 force{};
  if (!body_valid(body) || !(last_substep_dt_ > 0)) return force;
  const b3BodyId id = body_id(body);
  const int capacity = b3Body_GetContactCapacity(id);
  if (capacity <= 0) return force;
  std::vector<b3ContactData> data(static_cast<std::size_t>(capacity));
  const int n = b3Body_GetContactData(id, data.data(), capacity);
  for (int i = 0; i < n; ++i) {
    const b3ContactData& c = data[static_cast<std::size_t>(i)];
    if (!b3Shape_IsValid(c.shapeIdA) || !b3Shape_IsValid(c.shapeIdB)) continue;
    const Body a = body_of(b3Shape_GetBody(c.shapeIdA)), b = body_of(b3Shape_GetBody(c.shapeIdB));
    const Body other = a == body ? b : a;
    bool skip = false;
    for (const Body& o : ignore) skip = skip || o == other;
    if (skip) continue;
    if (category != ~0ull && !(b3Shape_GetFilter(a == body ? c.shapeIdA : c.shapeIdB).categoryBits & category)) continue;
    // The solver gives B the impulse (normal from A to B, the central friction), A its opposite.
    b3Vec3 impulse = b3Vec3_zero;
    for (int m = 0; m < c.manifoldCount; ++m) {
      const b3Manifold& mf = c.manifolds[m];
      f32 normal = 0;
      for (int p = 0; p < mf.pointCount; ++p) normal += mf.points[p].normalImpulse;
      impulse = b3Add(impulse, b3MulAdd(mf.frictionImpulse, normal, mf.normal));
    }
    const Vec3 f = kv(impulse) * (1 / last_substep_dt_);
    force = b == body ? force + f : force - f;
  }
  return force;
}

RayHit World::cast_ray_ignoring(Vec3 origin, Vec3 translation, Span<const Body> ignore, QueryFilter query) const {
  RayHit hit;
  if (!valid() || !finite_vec(origin) || !finite_vec(translation)) return hit;
  b3QueryFilter filter = b3DefaultQueryFilter();
  filter.maskBits = query.mask_bits;
  filter.categoryBits = query.category_bits;
  struct Closest {
    Span<const Body> ignore;
    b3ShapeId shape = b3_nullShapeId;
    b3Pos point{};
    b3Vec3 normal{};
    f32 fraction = 1;
  } closest;
  closest.ignore = ignore;
  auto callback = [](b3ShapeId shape, b3Pos point, b3Vec3 normal, float fraction, uint64_t, int, int, void* context) -> float {
    Closest* c = static_cast<Closest*>(context);
    if (b3Shape_IsSensor(shape)) return -1.0f;
    const u64 body = b3StoreBodyId(b3Shape_GetBody(shape));
    for (const Body& b : c->ignore)
      if (b.id == body) return -1.0f;
    c->shape = shape;
    c->point = point;
    c->normal = normal;
    c->fraction = fraction;
    return fraction;
  };
  b3World_CastRay(world_id(world_), bv(origin), bv(translation), filter, callback, &closest);
  if (B3_IS_NULL(closest.shape)) return hit;
  hit.hit = true;
  hit.shape = shape_of(closest.shape);
  hit.body = shape_body_checked(closest.shape);
  hit.point = kv(closest.point);
  hit.normal = kv(closest.normal);
  hit.fraction = closest.fraction;
  return hit;
}

RayHit World::cast_ray(Vec3 origin, Vec3 translation, QueryFilter query, Body ignore) const {
  RayHit hit;
  if (!valid() || !finite_vec(origin) || !finite_vec(translation)) return hit;
  b3QueryFilter filter = b3DefaultQueryFilter();
  filter.maskBits = query.mask_bits;
  filter.categoryBits = query.category_bits;
  // Closest non-sensor hit: returning the fraction clips the ray, -1 skips a shape.
  struct Closest {
    u64 ignore = 0;
    b3ShapeId shape = b3_nullShapeId;
    b3Pos point{};
    b3Vec3 normal{};
    f32 fraction = 1;
  } closest;
  closest.ignore = ignore.id;
  auto callback = [](b3ShapeId shape, b3Pos point, b3Vec3 normal, float fraction, uint64_t, int, int, void* context) -> float {
    Closest* c = static_cast<Closest*>(context);
    if (b3Shape_IsSensor(shape) || (c->ignore && b3StoreBodyId(b3Shape_GetBody(shape)) == c->ignore)) return -1.0f;
    c->shape = shape;
    c->point = point;
    c->normal = normal;
    c->fraction = fraction;
    return fraction;
  };
  b3World_CastRay(world_id(world_), bv(origin), bv(translation), filter, callback, &closest);
  if (B3_IS_NULL(closest.shape)) return hit;
  hit.hit = true;
  hit.shape = shape_of(closest.shape);
  hit.body = shape_body_checked(closest.shape);
  hit.point = kv(closest.point);
  hit.normal = kv(closest.normal);
  hit.fraction = closest.fraction;
  return hit;
}

RayHit World::cast_sphere(Vec3 origin, f32 radius, Vec3 translation, QueryFilter query, Body ignore) const {
  RayHit hit;
  if (!valid() || !finite_vec(origin) || !finite_vec(translation) || !(radius > 0)) return hit;
  b3QueryFilter filter = b3DefaultQueryFilter();
  filter.maskBits = query.mask_bits;
  filter.categoryBits = query.category_bits;
  const b3Vec3 point{0, 0, 0};
  b3ShapeProxy proxy{&point, 1, radius};
  struct Closest {
    u64 ignore = 0;
    b3ShapeId shape = b3_nullShapeId;
    b3Pos point{};
    b3Vec3 normal{};
    f32 fraction = 1;
  } closest;
  closest.ignore = ignore.id;
  auto callback = [](b3ShapeId shape, b3Pos p, b3Vec3 n, float fraction, uint64_t, int, int, void* context) -> float {
    Closest* c = static_cast<Closest*>(context);
    if (b3Shape_IsSensor(shape) || (c->ignore && b3StoreBodyId(b3Shape_GetBody(shape)) == c->ignore)) return -1.0f;
    c->shape = shape;
    c->point = p;
    c->normal = n;
    c->fraction = fraction;
    return fraction;
  };
  b3World_CastShape(world_id(world_), bv(origin), &proxy, bv(translation), filter, callback, &closest);
  if (B3_IS_NULL(closest.shape)) return hit;
  hit.hit = true;
  hit.shape = shape_of(closest.shape);
  hit.body = shape_body_checked(closest.shape);
  hit.point = kv(closest.point);
  hit.normal = kv(closest.normal);
  hit.fraction = closest.fraction;
  return hit;
}

namespace {
struct MoverFilter {
  u64 ignore = 0;
  std::vector<MoverPlane>* out = nullptr;
  Vec3 origin;
};
bool mover_accepts(b3ShapeId shape, void* context) {
  const MoverFilter* f = static_cast<const MoverFilter*>(context);
  if (b3Shape_IsSensor(shape)) return false;
  return !(f->ignore && b3StoreBodyId(b3Shape_GetBody(shape)) == f->ignore);
}
b3Capsule capsule_of(const Capsule& c) { return {bv(c.center1), bv(c.center2), c.radius}; }
}  // namespace

f32 World::cast_mover(Vec3 origin, const Capsule& capsule, Vec3 translation, QueryFilter query, Body ignore) const {
  if (!valid() || !finite_vec(origin) || !finite_vec(translation)) return 0;
  b3QueryFilter filter = b3DefaultQueryFilter();
  filter.maskBits = query.mask_bits;
  filter.categoryBits = query.category_bits;
  MoverFilter f;
  f.ignore = ignore.id;
  const b3Capsule c = capsule_of(capsule);
  return b3World_CastMover(world_id(world_), bv(origin), &c, bv(translation), filter, &mover_accepts, &f);
}

void World::collide_mover(Vec3 origin, const Capsule& capsule, QueryFilter query, Body ignore, std::vector<MoverPlane>& out) const {
  out.clear();
  if (!valid() || !finite_vec(origin)) return;
  b3QueryFilter filter = b3DefaultQueryFilter();
  filter.maskBits = query.mask_bits;
  filter.categoryBits = query.category_bits;
  MoverFilter f;
  f.ignore = ignore.id;
  f.out = &out;
  f.origin = origin;
  const b3Capsule c = capsule_of(capsule);
  auto callback = [](b3ShapeId shape, const b3PlaneResult* planes, int count, void* context) -> bool {
    MoverFilter* f = static_cast<MoverFilter*>(context);
    if (!mover_accepts(shape, context)) return true;
    for (int i = 0; i < count && f->out->size() < 32; ++i) {
      MoverPlane p;
      p.normal = kv(planes[i].plane.normal);
      p.offset = planes[i].plane.offset;
      p.point = f->origin + kv(planes[i].point);
      p.shape = shape_of(shape);
      p.body = body_of(b3Shape_GetBody(shape));
      f->out->push_back(p);
    }
    return true;
  };
  b3World_CollideMover(world_id(world_), bv(origin), &c, filter, callback, &f);
}

void World::explode(Vec3 center, f32 radius, f32 falloff, f32 impulse_per_area, u64 mask_bits) {
  if (!valid() || !finite_vec(center) || !(radius > 0)) return;
  b3ExplosionDef def = b3DefaultExplosionDef();
  def.maskBits = mask_bits;
  def.position = bv(center);
  def.radius = radius;
  def.falloff = max_of(0.0f, falloff);
  def.impulsePerArea = impulse_per_area;
  b3World_Explode(world_id(world_), &def);
}

void World::push_body(Body body, Vec3 point, Vec3 normal, Vec3 velocity) {
  if (!body_valid(body) || body_type(body) != BodyType::dynamic) return;
  const b3BodyId id = body_id(body);
  const f32 inv_mass = b3Body_GetInverseMass(id);
  const b3Matrix3 inv_i = b3Body_GetWorldInverseRotationalInertia(id);
  const Vec3 r = point - kv(b3Body_GetWorldCenter(id));
  const Vec3 rn = cross(r, normal);
  const b3Vec3 irn = b3MulMV(inv_i, bv(rn));
  const f32 k = inv_mass + dot(rn, kv(irn));
  if (!(k > 0)) return;
  const Vec3 vb = kv(b3Body_GetLinearVelocity(id)) + cross(kv(b3Body_GetAngularVelocity(id)), r);
  const f32 vn = dot(vb - velocity, normal);
  const f32 impulse = max_of(-vn / k, 0.0f);
  if (impulse > 0) b3Body_ApplyLinearImpulse(id, bv(normal * impulse), bv(point), true);
}

// ---------------------------------------------------------------------------
// character mover

Capsule CharacterMover::capsule() const {
  Capsule c;
  c.radius = settings.radius;
  c.center1 = {0, 0, settings.step_height + settings.radius};
  c.center2 = {0, 0, max_of(settings.height - settings.radius, c.center1.z + 0.01f)};
  return c;
}

bool CharacterMover::step(World& world, f32 dt, Vec3 wish, bool jump, bool sprint, Body self) {
  if (!(dt > 0) || !world.valid()) return false;
  const Settings& s = settings;
  bool jumped = false;
  // Friction on the ground (linear above stop_speed, constant below).
  Vec3 horizontal{velocity_.x, velocity_.y, 0};
  const f32 speed = length(horizontal);
  if (on_ground_) {
    if (speed < 0.05f) { velocity_.x = velocity_.y = 0; }
    else {
      const f32 control = speed < s.stop_speed ? s.stop_speed : speed;
      const f32 ratio = max_of(0.0f, speed - control * s.friction * dt) / speed;
      velocity_.x *= ratio;
      velocity_.y *= ratio;
    }
  }
  const f32 max_speed = sprint ? s.max_speed * max_of(1.0f, s.sprint) : s.max_speed;
  wish.z = 0;
  f32 wish_len = length(wish);
  if (wish_len > 1) { wish = wish / wish_len; wish_len = 1; }
  const Vec3 dir = wish_len > 1e-4f ? wish / wish_len : Vec3{};
  const f32 desired = max_speed * wish_len;
  if (on_ground_) velocity_.z = 0;
  // Accelerate along the wish direction up to the desired speed.
  const f32 current = dot(velocity_, dir);
  const f32 add = desired - current;
  if (add > 0 && wish_len > 0) {
    const f32 accel = min_of(add, s.accelerate * max_speed * dt * (on_ground_ ? 1.0f : s.air_control));
    velocity_ += dir * accel;
  }
  if (jump && on_ground_) {
    velocity_.z = s.jump_speed;
    on_ground_ = false;
    jumped = true;
  }
  velocity_.z -= s.gravity * dt;

  // Pogo: a damped spring between the lower sphere and the ground carries the capsule over steps.
  const Capsule cap = capsule();
  const f32 rest = s.step_height + s.radius;
  const f32 ray = rest + s.radius;
  const Vec3 ray_origin = position_ + cap.center1;
  const RayHit ground = world.cast_sphere(ray_origin, s.radius * 0.6f, Vec3{0, 0, -ray}, s.mask_bits, self);
  const f32 min_normal_z = kern::dm::cos(clamp(s.max_slope_deg, 0.0f, 89.0f) * 0.0174532925f);
  if (!ground.hit || velocity_.z > 0 || ground.normal.z < min_normal_z) {
    on_ground_ = false;
    pogo_ = 0;
  } else {
    on_ground_ = true;
    const f32 current_length = ground.fraction * ray + s.radius * 0.6f;
    const f32 zeta = 0.7f, omega = 2 * 3.14159265f * 4.0f, oh = omega * dt;
    pogo_ = (pogo_ - omega * oh * (current_length - rest)) / (1 + 2 * zeta * oh + oh * oh);
  }

  const Vec3 start = position_;
  const Vec3 target = position_ + velocity_ * dt + Vec3{0, 0, pogo_ * dt};
  for (int iteration = 0; iteration < 5; ++iteration) {
    world.collide_mover(position_, cap, s.mask_bits, self, planes_);
    std::vector<b3CollisionPlane> cp(planes_.size());
    for (std::size_t i = 0; i < planes_.size(); ++i) cp[i] = {{bv(planes_[i].normal), planes_[i].offset}, FLT_MAX, 0, true};
    const b3PlaneSolverResult r = b3SolvePlanes(bv(target - position_), cp.data(), static_cast<int>(cp.size()));
    Vec3 delta = kv(r.delta);
    const f32 fraction = world.cast_mover(position_, cap, delta, s.mask_bits, self);
    delta = delta * fraction;
    position_ += delta;
    if (dot(delta, delta) < 1e-4f) {
      // Clip the velocity against the final planes so pressing into a wall builds no speed.
      velocity_ = kv(b3ClipVector(bv(velocity_), cp.data(), static_cast<int>(cp.size())));
      break;
    }
    if (iteration == 4) velocity_ = kv(b3ClipVector(bv(velocity_), cp.data(), static_cast<int>(cp.size())));
  }
  (void)start;
  // Push dynamic bodies the mover touches.
  if (s.push_strength > 0)
    for (const MoverPlane& p : planes_)
      if (world.body_valid(p.body) && world.body_type(p.body) == BodyType::dynamic)
        world.push_body(p.body, p.point, p.normal * -1.0f, velocity_ * s.push_strength);
  return jumped;
}

i32 World::awake_body_count() const { return valid() ? b3World_GetAwakeBodyCount(world_id(world_)) : 0; }

// ---------------------------------------------------------------------------
// mouse grab

bool MouseGrab::begin(World& world, Body body, Vec3 point, f32 stiffness_hertz, bool hold_rotation) {
  end();
  if (!world.body_valid(body) || world.body_type(body) != BodyType::dynamic || !finite_vec(point)) return false;
  BodySettings ms;
  ms.type = BodyType::kinematic;
  ms.position = point;
  ms.enable_sleep = false;
  const Body mouse = world.create_body(ms);
  if (!mouse.valid()) return false;
  JointSettings js;
  js.type = JointType::motor;
  js.body_a = mouse;
  js.body_b = body;
  js.frame_b.position = world.local_point(body, point);
  js.linear_hertz = stiffness_hertz;
  js.linear_damping_ratio = 1;
  const f32 g = length(world.gravity());
  js.max_spring_force = 100 * max_of(0.001f, world.mass(body)) * max_of(g, 1.0f);
  js.angular_hertz = 0;
  js.max_spring_torque = 0;
  if (hold_rotation) {
    // The mouse body stays unrotated: the joint holds the body at the orientation it had.
    const Quat q = world.pose(body).rotation;
    js.frame_b.rotation = Quat{-q.x, -q.y, -q.z, q.w};
    js.angular_hertz = stiffness_hertz * 0.5f;
    js.angular_damping_ratio = 1;
    js.max_spring_torque = 0.25f * js.max_spring_force;  // N*m: the hand's grip, a quarter metre lever
  }
  const Joint joint = world.create_joint(js);
  if (!joint.valid()) { world.destroy_body(mouse); return false; }
  world_ = &world;
  mouse_ = mouse;
  body_ = body;
  joint_ = joint;
  target_ = point;
  local_ = js.frame_b.position;
  max_force_ = js.max_spring_force;
  world.set_awake(body, true);
  return true;
}

Vec3 MouseGrab::anchor() const { return world_ && world_->body_valid(body_) ? world_->world_point(body_, local_) : target_; }

void MouseGrab::update(f32 dt) {
  if (!world_ || !(dt > 0)) return;
  if (!world_->body_valid(body_)) { end(); return; }
  world_->set_target_pose(mouse_, Pose{target_, Quat{}}, dt);
}

void MouseGrab::end() {
  if (world_) {
    world_->destroy_joint(joint_, true);
    world_->destroy_body(mouse_);
  }
  world_ = nullptr;
  mouse_ = body_ = {};
  joint_ = {};
}

// ---------------------------------------------------------------------------
// hull geometry

bool hull_mesh(Span<const Vec3> points, MeshData& out, Vec3 color) {
  out.clear();
  if (points.size < 4 || points.size > 4096) return false;
  std::vector<b3Vec3> pts;
  pts.reserve(points.size);
  for (const Vec3& p : points) {
    if (!finite_vec(p)) return false;
    pts.push_back(bv(p));
  }
  b3HullData* hull = b3CreateHull(pts.data(), static_cast<int>(pts.size()), B3_MAX_HULL_VERTICES);
  if (!hull) return false;
  const b3Vec3* hp = b3GetHullPoints(hull);
  const b3HullHalfEdge* edges = b3GetHullEdges(hull);
  const b3HullFace* faces = b3GetHullFaces(hull);
  const b3Plane* planes = b3GetHullPlanes(hull);
  for (int f = 0; f < hull->faceCount; ++f) {
    const Vec3 n = kv(planes[f].normal);
    std::vector<Vec3> poly;
    int e = faces[f].edge, guard = 0;
    do {
      poly.push_back(kv(hp[edges[e].origin]));
      e = edges[e].next;
    } while (e != faces[f].edge && ++guard < B3_MAX_HULL_EDGES);
    for (std::size_t k = 1; k + 1 < poly.size(); ++k) {
      Vec3 a = poly[0], b = poly[k], c = poly[k + 1];
      if (dot(cross(b - a, c - a), n) < 0) std::swap(b, c);
      out.push(a, n, color, {0, 0});
      out.push(b, n, color, {0, 0});
      out.push(c, n, color, {0, 0});
    }
  }
  b3DestroyHull(hull);
  return out.vertex_count() >= 12;
}

}  // namespace kern::physics
