// Rigid-body physics: a C++ layer over Box3D (kern/third_party/box3d), compiled
// into the same WebAssembly module as the renderer. Link with
// `kern/build.sh --physics`.
//
// Conventions match the renderer: metres, seconds, kilograms, Z up, quaternions
// (x, y, z, w). Handles are plain 64-bit values (Box3D ids packed), 0 = none.
// A World owns everything created in it; destroying the World frees it all.
#pragma once

#include <unordered_map>
#include <vector>

#include "kern/geo/mesh_data.h"
#include "kern/math/math.h"

namespace kern::physics {

enum class KERN_BLUEPRINT_TYPE BodyType : u8 { fixed = 0, kinematic = 1, dynamic = 2 };
enum class KERN_BLUEPRINT_TYPE ShapeKind : u8 { box, sphere, capsule, hull, mesh };

/// What a surface is made of, where a pair of materials has its own measured friction (two
/// materials do not simply combine: TPU on cotton has its own measured value, not the mean of
/// TPU on TPU and cotton on cotton). Any pair
/// not in surface_friction() combines the shapes' friction as Box3D does, sqrt(a x b).
enum class KERN_BLUEPRINT_TYPE Surface : u8 { none, cloth, tpu, floor };
const char* surface_name(Surface s);
bool parse_surface(const std::string& name, Surface& out);
/// The friction of a pair of surfaces, or < 0 when the pair has no value of its own.
f32 surface_friction(Surface a, Surface b);
/// Box3D's native joints. (The editor's "rope" and "friction" are a limited
/// distance joint and a motor joint without springs.)
enum class KERN_BLUEPRINT_TYPE JointType : u8 { revolute, distance, prismatic, wheel, weld, motor, spherical, parallel, filter };

struct KERN_BLUEPRINT_TYPE Body { u64 id = 0; bool valid() const { return id != 0; } bool operator==(const Body& o) const { return id == o.id; } };
struct KERN_BLUEPRINT_TYPE Shape { u64 id = 0; bool valid() const { return id != 0; } bool operator==(const Shape& o) const { return id == o.id; } };
struct KERN_BLUEPRINT_TYPE Joint { u64 id = 0; bool valid() const { return id != 0; } bool operator==(const Joint& o) const { return id == o.id; } };

struct KERN_BLUEPRINT_TYPE Pose {
  Vec3 position;
  Quat rotation;
};

/// Box3D's length unit, for the whole process: how many of its units are one metre (Box3D
/// "b3SetLengthUnitsPerMeter"; default 1). Its tolerances - linear slop, speculative distance, AABB
/// margins - are fixed lengths of that unit. Call before the first world is created.
void set_length_units(f32 units_per_metre);
f32 length_units();

struct KERN_BLUEPRINT_TYPE WorldSettings {
  Vec3 gravity{0, 0, -9.80665f};
  bool enable_sleep = true;
  bool enable_continuous = true;
  f32 restitution_threshold = 1;  // m/s; slower impacts do not bounce
  i32 restitution_iterations = 2; // 0..63
  bool restitution_propagation = false;
  f32 hit_event_threshold = 1;    // m/s
  // Contact softness (Box3D "World Definition"): stiffness, bounciness and the cap on overlap push-out.
  f32 contact_hertz = 30, contact_damping_ratio = 10, contact_speed = 3;  // Hz, -, m/s
  f32 maximum_linear_speed = 400;  // m/s
  // How two touching shapes of equal priority combine their friction (ShapeMaterial::priority).
  // false: Box3D's root of the product. true: MuJoCo's rule (mj_contactParam), the larger of the two
  // - the Micro Duck's world, in which its policies were trained (GameWorld sets it for a level with
  // a walker). A pair of surfaces with a friction of its own (surface_friction) keeps it either way.
  bool mujoco_friction = false;
};

struct KERN_BLUEPRINT_TYPE BodySettings {
  BodyType type = BodyType::dynamic;
  Vec3 position;
  Quat rotation;
  Vec3 linear_velocity, angular_velocity;
  f32 linear_damping = 0, angular_damping = 0, gravity_scale = 1;
  bool enable_sleep = true, awake = true, enabled = true, bullet = false;
  u64 user = 0;  // returned by World::body_user
};

/// What a query (a ray, a cast, a mover) meets - Box3D's b3QueryFilter. A query has a category of
/// its own and a mask, as a shape has (ShapeMaterial): it meets a shape when
///   (shape.category_bits & query.mask_bits) != 0 && (shape.mask_bits & query.category_bits) != 0
/// - the mask says which categories of shapes the query accepts, the category lets a shape leave
/// out certain queries (a camera ray, a projectile). The default meets everything; a plain number
/// is the mask alone.
struct KERN_BLUEPRINT_TYPE QueryFilter {
  u64 mask_bits = ~0ull, category_bits = ~0ull;
  QueryFilter() = default;
  QueryFilter(u64 mask, u64 category = ~0ull) : mask_bits(mask), category_bits(category) {}
};

struct KERN_BLUEPRINT_TYPE ShapeMaterial {
  f32 density = 1;            // kg/m^3
  f32 friction = 0.6f;
  f32 restitution = 0;        // 0..1
  f32 rolling_resistance = 0; // spheres, capsules, hulls (Box3D: a quarter of the inner radius)
  /// MuJoCo's contact law for the shape's contact points, in place of Box3D's own contact (the Box3D
  /// patch, "KERN: soft contact"; docs/physics.md): per point a friction pyramid of soft rows,
  /// R f = aref - a with aref = -damping x speed + stiffness x d x depth, once per step.
  /// soft_mass: the point mass in kg (1 / MuJoCo's body_invweight0; 0: Box3D's contact),
  /// soft_stiffness in 1/s^2 and soft_damping in 1/s (MuJoCo's K and B of solref),
  /// soft_impedance: solimp (d0, dwidth, width in m, midpoint, power).
  f32 soft_mass = 0, soft_stiffness = 0, soft_damping = 0;
  f32 soft_impedance[5] = {0.9f, 0.95f, 0.001f, 0.5f, 2.0f};
  bool sensor = false;
  u64 category_bits = 1, mask_bits = ~0ull;
  i32 group_index = 0;
  bool contact_events = true, sensor_events = true, hit_events = false;
  u64 user = 0;               // returned by World::shape_user
  Surface surface = Surface::none;
  /// MuJoCo's geom priority (0..255): where two shapes touch and one has the higher priority, its
  /// friction alone is the contact's (MuJoCo: mj_contactParam). Equal: the surfaces' own friction, else
  /// the root of the product - or, in a world with WorldSettings::mujoco_friction, the larger.
  i32 priority = 0;
  /// MuJoCo's geom condim, 1 or 3: a pair of shapes touches without friction where its condim is 1 -
  /// the higher priority's, at equal priority the larger of the two (mj_contactParam). So a shape of
  /// condim 1 grips a shape of condim 3 with the friction the two mix to, and slides on another of
  /// condim 1. Any other value is MuJoCo's default, 3 (0, a value nobody set, so that a material
  /// filled in field by field - a Blueprint's - is the same as one built here).
  i32 condim = 0;
};

struct KERN_BLUEPRINT_TYPE ShapeSettings {
  ShapeKind kind = ShapeKind::box;
  Vec3 center;               // body-local placement of the shape
  Quat rotation;
  Vec3 size{1, 1, 1};        // box: full extents
  f32 radius = 0.5f;         // sphere, capsule
  f32 length = 1;            // capsule: distance between the hemisphere centres, along the shape's Z
  Span<const Vec3> points;   // hull: points in shape space (4..128 after hull reduction); mesh: vertices
  Span<const u32> indices;   // mesh: 3 per triangle, counter-clockwise (static bodies only)
  // Hull: the points it touches a flat face with, in shape space, and each point's neighbours along
  // the edges of their convex hull - point i's are contact_edges[contact_edge_start[i]...] up to
  // the first negative entry. On a face of another hull the contact points are then found the way
  // MuJoCo finds them for a mesh on a plane. contact_band 0: MuJoCo's own rule - the deepest point,
  // reached by climbing along the edges from point 0, and up to two of its neighbours below the face
  // and at least contact_spacing away. contact_band > 0: MuJoCo Warp's rule - up to four points below
  // the face and at most contact_band above the deepest: the deepest, the one furthest from it, the
  // one furthest from their line, the one furthest from the triangle's other two sides. Elsewhere
  // the shape collides as its hull. Empty: the hull's own contact points.
  Span<const Vec3> contact_points;
  Span<const i32> contact_edge_start, contact_edges;
  f32 contact_spacing = 0;
  f32 contact_band = 0;
  ShapeMaterial material;
};

/// One definition for all joint types; each type reads the fields it needs.
/// Local frames: revolute, spherical and parallel joints work about the frame's
/// Z axis, prismatic and wheel joints along its X axis (see frame_from_axis).
struct KERN_BLUEPRINT_TYPE JointSettings {
  JointType type = JointType::revolute;
  Body body_a, body_b;
  Pose frame_a, frame_b;         // in body-local space
  bool collide_connected = false;
  // springs: revolute, prismatic, distance, spherical, wheel (suspension), parallel
  bool enable_spring = false;
  f32 hertz = 0, damping_ratio = 0;
  // limits: revolute (radians), prismatic and wheel (metres), distance (min/max length), spherical (cone angle = upper)
  bool enable_limit = false;
  f32 lower = 0, upper = 0;
  // motors: revolute and wheel use torque, prismatic and distance use force, spherical uses torque + motor_velocity
  bool enable_motor = false;
  f32 motor_speed = 0, max_motor_torque = 0, max_motor_force = 0;
  /// Revolute: the rotor inertia of a geared drive as the joint sees it (reflected inertia, MuJoCo's
  /// armature), kg*m^2. It resists a change of the joint speed, not the two bodies turning together.
  f32 armature = 0;
  Vec3 motor_velocity;
  f32 length = 1;                // distance joint rest length
  // weld joint softness (0 hertz = rigid)
  f32 linear_hertz = 0, angular_hertz = 0, linear_damping_ratio = 1, angular_damping_ratio = 1;
  // motor joint: velocity drive and spring towards frame alignment
  Vec3 linear_velocity, angular_velocity;
  f32 max_velocity_force = 0, max_velocity_torque = 0, max_spring_force = 0, max_spring_torque = 0;
  // wheel joint steering (Box3D b3WheelJointDef): the wheel turns about the suspension axis towards
  // `target_steering` (radians) with a spring-damper servo of at most `max_steering_torque`;
  // without it the wheel is fixed forward
  bool enable_steering = false, enable_steering_limit = false;
  f32 steering_hertz = 0, steering_damping_ratio = 0, target_steering = 0, max_steering_torque = 0;
  f32 steering_lower = 0, steering_upper = 0;
  // parallel joint
  f32 max_torque = 0;
  // Joint softness of the solver (0 = Box3D defaults); keep below half the sub-step rate.
  f32 constraint_hertz = 0, constraint_damping_ratio = 0;
  u64 user = 0;
};

/// Local joint frame at `anchor` whose X (x_axis = true) or Z axis points along `axis`.
Pose frame_from_axis(Vec3 anchor, Vec3 axis, bool x_axis);

struct KERN_BLUEPRINT_TYPE RayHit {
  bool hit = false;
  Shape shape;
  Body body;
  Vec3 point, normal;
  f32 fraction = 0;
};

struct KERN_BLUEPRINT_TYPE TouchEvent {
  Shape shape_a, shape_b;  // for sensor events: a = sensor, b = visitor
  Body body_a, body_b;
};

struct KERN_BLUEPRINT_TYPE HitEvent {
  Shape shape_a, shape_b;
  Body body_a, body_b;
  Vec3 point, normal;
  f32 approach_speed = 0;
};

struct KERN_BLUEPRINT_TYPE ContactPoint {
  Vec3 point, normal;     // world space; normal points from shape A to shape B
  f32 separation = 0;     // negative when penetrating
  f32 impulse = 0;        // normal impulse of the last sub-step
  f32 step_impulse = 0;   // normal impulse of the whole last step
};

/// A contact plane of a character mover (relative to the mover's origin).
struct KERN_BLUEPRINT_TYPE MoverPlane {
  Vec3 normal;            // outward, away from the shape
  f32 offset = 0;         // separation of a point p = dot(normal, p) - offset
  Vec3 point;             // closest point on the shape (world space)
  Shape shape;
  Body body;
};

/// Capsule along Z between two sphere centres (relative to an origin).
struct KERN_BLUEPRINT_TYPE Capsule {
  Vec3 center1, center2;
  f32 radius = 0.3f;
};

struct KERN_BLUEPRINT_TYPE MotionLocks {
  bool linear[3] = {false, false, false};
  bool angular[3] = {false, false, false};
  f32 hertz = 0;  // how stiff the lock holds (Box3D joint "constraint hertz"); 0 = Box3D's 60 Hz
};

struct KERN_BLUEPRINT_TYPE Version { i32 major = 0, minor = 0, revision = 0; };
Version version();

class World {
 public:
  World() = default;
  ~World() { destroy(); }
  World(const World&) = delete;
  World& operator=(const World&) = delete;

  bool create(const WorldSettings& settings);
  void destroy();
  bool valid() const;

  Body create_body(const BodySettings& settings);
  void destroy_body(Body body);
  bool body_valid(Body body) const;
  /// Adds a shape; on failure returns an invalid handle and sets last_error().
  Shape create_shape(Body body, const ShapeSettings& settings);
  /// Removes one shape from its body (a static body's other shapes stay; a dynamic body's mass
  /// follows). A mesh shape's triangle data is freed with it.
  void destroy_shape(Shape shape);
  /// Triangle meshes alive (one per mesh shape).
  std::size_t mesh_count() const { return shape_meshes_.size(); }
  Joint create_joint(const JointSettings& settings);
  void destroy_joint(Joint joint, bool wake_bodies = true);
  bool joint_valid(Joint joint) const;

  /// Advances by `dt` seconds with `substeps` solver sub-steps and collects the events of this step.
  void step(f32 dt, i32 substeps);

  Pose pose(Body body) const;
  void set_pose(Body body, const Pose& pose);
  /// Moves a kinematic body so that it reaches `target` after `dt` (wakes touching bodies).
  void set_target_pose(Body body, const Pose& target, f32 dt);
  /// The body's centre of mass (world). linear_velocity and set_linear_velocity are of this point.
  Vec3 center(Body body) const;
  Vec3 linear_velocity(Body body) const;
  Vec3 angular_velocity(Body body) const;
  void set_linear_velocity(Body body, Vec3 v);
  void set_angular_velocity(Body body, Vec3 w);
  void apply_force(Body body, Vec3 force, Vec3 point);
  void apply_force_to_center(Body body, Vec3 force);
  void apply_torque(Body body, Vec3 torque);
  void apply_linear_impulse(Body body, Vec3 impulse, Vec3 point);
  void apply_linear_impulse_to_center(Body body, Vec3 impulse);
  void apply_angular_impulse(Body body, Vec3 impulse);
  void set_awake(Body body, bool awake);
  bool awake(Body body) const;
  f32 mass(Body body) const;
  BodyType body_type(Body body) const;
  /// Pose and velocities, to put a body back where it was.
  struct BodyState {
    Pose pose;
    Vec3 linear, angular;
  };
  BodyState body_state(Body body) const { return {pose(body), linear_velocity(body), angular_velocity(body)}; }
  void set_body_state(Body body, const BodyState& s) { set_pose(body, s.pose); set_linear_velocity(body, s.linear); set_angular_velocity(body, s.angular); }
  void set_body_type(Body body, BodyType type);
  /// What the body's shapes collide with (their mask bits, in shape order) - and setting it: one
  /// mask per shape (the last one repeats for the shapes beyond). The shapes' own categories stay,
  /// so queries still find them; contacts the new masks rule out end, others begin.
  void body_masks(Body body, std::vector<u64>& out) const;
  void set_body_masks(Body body, Span<const u64> masks);
  Vec3 local_point(Body body, Vec3 world_point) const;
  Vec3 world_point(Body body, Vec3 local_point) const;
  Vec3 world_vector(Body body, Vec3 local_vector) const;
  u64 body_user(Body body) const;
  u64 shape_user(Shape shape) const;
  Body shape_body(Shape shape) const;
  /// Restricts translation / rotation per world axis (a body that must stay upright, a 2D plane).
  /// Rotation: two locked axes leave the third to turn about, three stop it; one locked axis alone
  /// is not a lock Box3D has and locks nothing.
  void set_motion_locks(Body body, const MotionLocks& locks);
  /// Overrides the mass, scaling the inertia of the shapes' mass data to match.
  void set_mass(Body body, f32 mass);
  /// Overrides all mass properties: mass (kg), centre of mass (body-local) and the inertia tensor
  /// about it in body axes (kg*m^2: xx yy zz xy xz yz), e.g. from a robot description (MJCF, URDF).
  void set_mass_data(Body body, f32 mass, Vec3 center, const f32 inertia[6]);
  /// The mass properties Box3D holds for the body now, in the form set_mass_data takes them.
  /// False for a body that is not there.
  bool mass_data(Body body, f32& mass, Vec3& center, f32 inertia[6]) const;
  /// Joints whose constraint force (N) or torque (N*m) exceeds these values
  /// are reported in joint_events() after a step (0 = never).
  void set_joint_thresholds(Joint joint, f32 force, f32 torque);
  Vec3 joint_force(Joint joint) const;
  /// Motor of a revolute (rad/s, N*m), prismatic (m/s, N), distance (m/s, N) or spherical joint (torque only).
  void set_joint_motor(Joint joint, bool enable, f32 speed, f32 max_force);
  /// Wheel joints: the steering servo's target angle (radians), and the angle it has now.
  void set_wheel_steering(Joint joint, f32 target);
  f32 wheel_steering(Joint joint) const;
  /// Revolute joints: angle of B relative to A (radians, from the reference angle); 0 for others.
  f32 joint_angle(Joint joint) const;
  /// A revolute joint's drive: `torque` (N*m) about the hinge axis on body B and its reaction on
  /// body A, for the next step (as apply_torque: a force of one step).
  void apply_joint_torque(Joint joint, f32 torque);
  /// The torque (N*m) a revolute joint's motor gave in the last step (set_joint_motor: with speed 0
  /// it is the joint's friction), about the hinge axis on body B.
  f32 joint_motor_torque(Joint joint) const;
  /// What a torque at a revolute joint has to turn, kg*m^2: the two bodies about the hinge axis as
  /// the joint sees them, and the armature.
  f32 joint_axial_inertia(Joint joint) const;
  /// A revolute joint's friction as MuJoCo has it (frictionloss), for a joint with an armature: a
  /// soft row on the joint's speed, solved once per step with the robot's joints and soft contacts
  /// and held over the step. torque: the most it gives (N*m; 0: none), rate: 1/s, softness:
  /// 1/(kg*m^2) (MuJoCo: B of the friction's solref; (1 - d) / d x dof_invweight0).
  void set_joint_friction(Joint joint, f32 torque, f32 rate, f32 softness);
  /// What that friction gave in the last step (N*m, about the hinge axis on body B).
  f32 joint_friction_torque(Joint joint) const;
  /// The drive of a revolute joint with an armature: a torque on its rotor (N*m) and a viscous damping
  /// of the rotor's speed (N*m*s/rad), until set anew. Solved once per step with the robot's joints;
  /// the damping as MuJoCo's Euler integrator takes a joint's (implicitly in the step's last pass).
  /// Without gear play the torque acts as apply_joint_torque's would.
  void set_joint_drive(Joint joint, f32 torque, f32 damping);
  /// The rotor's own speed of a joint with an armature (rad/s): the joint's speed less the play's.
  f32 joint_rotor_speed(Joint joint) const;
  /// Gear play of a revolute joint with an armature, as MuJoCo has a second hinge in series with a
  /// servo's (Pollen's "backlash" joints): between the rotor - armature, friction, drive - and the link
  /// lies an angle of its own, free within [lower, upper] (rad), with an inertia (kg*m^2, > 0) and a
  /// damping (N*m*s/rad) of its own; beyond an end of the range a soft row pushes it back as MuJoCo's
  /// joint limit does: stiffness (1/s^2) and rate (1/s) are K and B of the limit's solref, impedance its
  /// solimp, softness the play hinge's inverse inertia (dof_invweight0, 1/(kg*m^2)). lower == upper: no
  /// play. joint_angle and joint_speed stay the link's (where a servo's encoder sits).
  struct KERN_BLUEPRINT_TYPE JointPlay {
    f32 lower = 0, upper = 0;
    f32 armature = 0, damping = 0;
    f32 stiffness = 0, rate = 0, softness = 0;
    f32 impedance[5] = {0.9f, 0.95f, 0.001f, 0.5f, 2.0f};
  };
  void set_joint_play(Joint joint, const JointPlay& play);
  /// The play's angle now (rad): the joint's angle less the rotor's.
  f32 joint_play_angle(Joint joint) const;
  bool joint_has_play(Joint joint) const;
  /// The limits of a revolute joint with an armature as MuJoCo has a joint's range: beyond an end of
  /// the range a soft row of the step's solve pushes the rotor back, solved together with the
  /// robot's contacts, joint friction and drives - so a motor that presses its joint into the stop is
  /// held by the stop and not by the floor. stiffness (1/s^2) and rate (1/s) are K and B of the
  /// limit's solref, impedance its solimp, softness the joint's inverse inertia (dof_invweight0,
  /// 1/(kg*m^2)). With gear play the range is the rotor's. softness 0: the joint keeps the engine's
  /// rigid limit (a row of every sub-step).
  struct KERN_BLUEPRINT_TYPE JointSoftLimit {
    f32 stiffness = 0, rate = 0, softness = 0;
    f32 impedance[5] = {0.9f, 0.95f, 0.001f, 0.5f, 2.0f};
  };
  void set_joint_soft_limit(Joint joint, const JointSoftLimit& limit);
  /// What the joint's soft limit gave in the last step (N*m; positive pushes the angle up).
  f32 joint_limit_torque(Joint joint) const;
  /// What turned a revolute joint over the last step, as a simulator in joint coordinates counts it
  /// (N*m about the hinge axis, positive turns B forward): the change per second of the angular
  /// momentum of everything beyond the joint, about its hinge, and of its rotor - row j of
  /// M q'' + c, the sum of all generalized forces on the joint. "Beyond" is the side of the joint
  /// that hangs on it: the one without a static body, else the lighter one. 0 until the joint has
  /// been asked for across two steps.
  f32 joint_inertial_torque(Joint joint);
  /// The rotor inertia of a revolute joint's drive (JointSettings::armature), kg*m^2.
  void set_joint_armature(Joint joint, f32 armature);
  f32 joint_armature(Joint joint) const;
  /// After the joint's bodies were put somewhere else, with other speeds (set_pose, set_linear_velocity,
  /// set_angular_velocity): a joint with an armature takes its rotor's speed from the two bodies again in
  /// the next step, as a new joint does, and joint_speed reads the bodies until then. Gear play that is
  /// taken up stays as it is. (The rotor's speed is the joint's own state; without this the next step
  /// would pull the link back to the speed the rotor had before.)
  void restart_joint(Joint joint);
  /// Revolute joints: angular speed of B relative to A about the hinge axis (rad/s); 0 for others.
  /// A joint with an armature: its angle's change over the last step, per second - the speed its
  /// link and rotor had together. (The rotor carries the joint's inertia; the two bodies' relative
  /// speed at the end of a step still holds what the last contact pass did to the light link alone.)
  f32 joint_speed(Joint joint) const;
  /// Revolute joints: a spring-damper toward `target` (radians) in physical units, stiffness N*m/rad
  /// and damping N*m*s/rad. Box3D's spring is set in Hertz and a damping ratio relative to the
  /// joint's axial effective mass; this converts with the current mass, so call it every step.
  /// The spring is solved implicitly (soft step): stable for any stiffness. stiffness <= 0 disables it.
  void set_joint_spring(Joint joint, f32 target, f32 stiffness, f32 damping);
  /// How far a point (world) lies from a hinge's axis, metres: the lever a force at the point has
  /// about the hinge. 0: no hinge.
  f32 hinge_lever(Joint joint, Vec3 point) const;
  Vec3 joint_torque(Joint joint) const;
  /// Touching contact points of a body (for debug views).
  void contact_points(Body body, std::vector<ContactPoint>& out) const;
  /// The bodies `body` touches now (a manifold with points), each with the summed normal impulse of
  /// the last sub-step (N*s): what a contact sensor reports (a sole on the floor, a link on a link).
  void touching(Body body, std::vector<std::pair<Body, f32>>& out) const;
  /// The same, counting only contacts in which both shapes carry a category bit of `category`
  /// (ShapeMaterial::category_bits): the touches of one kind of shape (a robot's soles among its parts).
  void touching_of(Body body, u64 category, std::vector<std::pair<Body, f32>>& out) const;
  /// The net contact force on `body` from every body not in `ignore` (world frame, N): normal and
  /// friction impulses of the last sub-step over its length - what MuJoCo's contact sensor gives as
  /// a net force ("netforce"). Zero before the first step.
  Vec3 contact_force(Body body, Span<const Body> ignore) const;
  /// The same, from the contacts in which `body`'s own shape carries a category bit of `category`
  /// (ShapeMaterial::category_bits): the force on one kind of its shapes (a robot's servo housings).
  Vec3 contact_force_of(Body body, u64 category, Span<const Body> ignore) const;

  /// Closest hit along origin + translation (non-sensor shapes whose category matches
  /// mask_bits; shapes of `ignore` are skipped, e.g. the body the ray starts in).
  RayHit cast_ray(Vec3 origin, Vec3 translation, QueryFilter filter = {}, Body ignore = {}) const;
  /// Closest hit that is not on any of `ignore` (a robot's sensor does not see its own links).
  RayHit cast_ray_ignoring(Vec3 origin, Vec3 translation, Span<const Body> ignore, QueryFilter filter = {}) const;
  /// Closest hit of a sphere swept along translation (a fat ray: ground probes that do not miss ledges).
  RayHit cast_sphere(Vec3 origin, f32 radius, Vec3 translation, QueryFilter filter = {}, Body ignore = {}) const;
  /// Character mover queries (Box3D "Character Mover"): how far the capsule can travel (0..1) and
  /// the planes it touches. Sensors and the shapes of `ignore` are skipped.
  f32 cast_mover(Vec3 origin, const Capsule& capsule, Vec3 translation, QueryFilter filter = {}, Body ignore = {}) const;
  void collide_mover(Vec3 origin, const Capsule& capsule, QueryFilter filter, Body ignore, std::vector<MoverPlane>& out) const;
  /// Radial impulse on spheres, capsules and hulls (b3World_Explode); negative impulse implodes.
  void explode(Vec3 center, f32 radius, f32 falloff, f32 impulse_per_area, u64 mask_bits = ~0ull);
  /// Impulse a mover moving with `velocity` applies to a dynamic body at `point` along `normal` (into the body).
  void push_body(Body body, Vec3 point, Vec3 normal, Vec3 velocity);

  // Events of the last step (shapes may have been destroyed since; check the bodies).
  const std::vector<TouchEvent>& contact_begin() const { return contact_begin_; }
  const std::vector<TouchEvent>& contact_end() const { return contact_end_; }
  const std::vector<TouchEvent>& sensor_begin() const { return sensor_begin_; }
  const std::vector<TouchEvent>& sensor_end() const { return sensor_end_; }
  const std::vector<HitEvent>& hits() const { return hits_; }
  /// Joints over their force/torque threshold in the last step (see set_joint_thresholds).
  const std::vector<Joint>& joint_events() const { return joint_events_; }

  u32 body_count() const { return static_cast<u32>(body_users_.size()); }
  i32 awake_body_count() const;
  u64 step_count() const { return steps_; }
  Vec3 gravity() const { return settings_.gravity; }

 private:
  u32 world_ = 0;  // packed b3WorldId, 0 = none
  WorldSettings settings_;
  std::unordered_map<u64, u64> body_users_, shape_users_;
  std::unordered_map<u64, u64> motion_locks_;  // body -> its b3MotionLockJoint
  struct Geared { f32 angle = 0, speed = 0; bool stepped = false, play = false; };
  std::unordered_map<u64, Geared> geared_;     // revolute joints with an armature: joint_speed
  // joint_inertial_torque: the bodies beyond a joint, and each body's momentum from step to step
  struct Limb { std::vector<u64> bodies; f32 side = 1, speed = 0, torque = 0; i32 steps = 0; u64 topology = 0; };
  struct Momentum { f32 v[3] = {}, l[3] = {}, force[3] = {}, torque[3] = {}; i32 steps = 0; };
  std::unordered_map<u64, Limb> limbs_;
  std::unordered_map<u64, Momentum> momenta_;
  u64 topology_ = 1;                           // counts bodies and joints coming and going
  void find_limb(u64 joint, Limb& limb) const;
  u64 lock_anchor_ = 0;                        // the fixed body the lock joints hold on to
  // b3MeshData of each mesh shape (b3CreateMeshShape keeps a reference: the data lives exactly as
  // long as its shape and is freed after the shape is gone - destroy_shape / destroy_body / destroy)
  std::unordered_map<u64, void*> shape_meshes_;
  std::vector<TouchEvent> contact_begin_, contact_end_, sensor_begin_, sensor_end_;
  std::vector<HitEvent> hits_;
  std::vector<Joint> joint_events_;
  u64 steps_ = 0;
  f32 last_substep_dt_ = 0;  // the length of the last step's sub-steps (contact_force)
};

/// Drags a dynamic body with a spring: a kinematic "mouse" body and a motor
/// joint (the same technique as the Box3D samples).
class MouseGrab {
 public:
  /// `hold_rotation`: the grab also keeps the body's orientation, as a hand holding it does (a
  /// point grab lets it swing and turn over).
  bool begin(World& world, Body body, Vec3 point, f32 stiffness_hertz = 7.5f, bool hold_rotation = false);
  void set_target(Vec3 target) { target_ = target; }
  Vec3 target() const { return target_; }
  void update(f32 dt);  // call before World::step
  void end();
  bool active() const { return world_ != nullptr; }
  Body body() const { return body_; }
  /// Where the grab holds the body (world), and the most force its spring pulls with (N).
  Vec3 anchor() const;
  f32 max_force() const { return max_force_; }

 private:
  World* world_ = nullptr;
  Body mouse_, body_;
  Joint joint_;
  Vec3 target_, local_;
  f32 max_force_ = 0;
};

/// A kinematic character controller on Box3D's mover API (the Box3D "Mover"
/// sample, Z up): a capsule outside the solver that accelerates with friction,
/// rides a damped "pogo" spring over steps and slopes, slides along the
/// collision planes (b3SolvePlanes), clips its velocity (b3ClipVector) and
/// pushes dynamic bodies it walks into.
class CharacterMover {
 public:
  struct KERN_BLUEPRINT_TYPE Settings {
    f32 radius = 0.4f;
    f32 height = 1.8f;           // feet to head
    f32 step_height = 0.45f;     // the pogo spring carries the capsule this high over the ground
    f32 max_speed = 6;           // m/s
    f32 accelerate = 10;         // 1/s
    f32 friction = 8;            // 1/s on the ground
    f32 air_control = 0.25f;
    f32 stop_speed = 3;          // m/s
    f32 jump_speed = 6;          // m/s
    f32 sprint = 1.6f;           // speed factor while sprinting (boost)
    f32 gravity = 20;            // m/s^2 (snappier than the world's)
    f32 max_slope_deg = 50;
    f32 push_strength = 1;       // 0 = dynamic bodies are not pushed
    u64 mask_bits = ~0ull;
  };
  Settings settings;
  /// `position` is the feet.
  void reset(Vec3 position) { position_ = position; velocity_ = {}; pogo_ = 0; on_ground_ = false; }
  /// One fixed step: `wish` is the desired horizontal direction * speed fraction (|wish| <= 1).
  /// Returns true when a jump started.
  bool step(World& world, f32 dt, Vec3 wish, bool jump, bool sprint, Body self);
  Vec3 position() const { return position_; }
  Vec3 velocity() const { return velocity_; }
  void set_velocity(Vec3 v) { velocity_ = v; }
  /// Leaves the ground with `speed` m/s upwards (the next step will not snap back down).
  void jump(f32 speed) { velocity_.z = speed; on_ground_ = false; pogo_ = 0; }
  bool on_ground() const { return on_ground_; }
  /// Planes touched in the last step (triggers and pickups the mover walked into).
  const std::vector<MoverPlane>& planes() const { return planes_; }
  Capsule capsule() const;   // relative to position()
  /// Everything a step carries over to the next (network play: what a server confirms and a client
  /// predicts from - the same state gives the same steps).
  struct State {
    Vec3 position, velocity;
    f32 pogo = 0;
    bool on_ground = false;
  };
  State state() const { return {position_, velocity_, pogo_, on_ground_}; }
  void set_state(const State& s) { position_ = s.position; velocity_ = s.velocity; pogo_ = s.pogo; on_ground_ = s.on_ground; }

 private:
  Vec3 position_, velocity_;
  f32 pogo_ = 0;
  bool on_ground_ = false;
  std::vector<MoverPlane> planes_;
};

/// Flat-shaded triangles of the convex hull of `points` (Box3D's hull builder).
/// Returns false when the points do not span a volume or exceed the hull limits.
bool hull_mesh(Span<const Vec3> points, MeshData& out, Vec3 color = {1, 1, 1});

}  // namespace kern::physics
