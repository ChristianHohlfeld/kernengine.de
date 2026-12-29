// Walkers: articulated robots that move on their own hinge servos, driven by a control policy.
//
// The Micro Duck is Pollen Robotics' 25 cm, 14-servo biped (github.com/pollen-robotics/microduck).
// It walks, turns, stands and gets up with "velstand", a neural network trained in MuJoCo
// (pollen-robotics/microduck_rl, Apache-2.0). Kern runs that network unchanged, on the model it was
// trained on (robot_allcollisions_backlash.xml: bodies, joints, masses, inertia tensors, colliding
// parts), with the observation, action and servo conventions of training. docs/walker.md has the
// whole contract, the measurements and what differs from MuJoCo.
//
// Generated data (tools/micro_duck_import.py): micro_duck_model.inc, micro_duck_velstand.inc;
// (tools/micro_duck_self_collision.py): micro_duck_self.inc.
#include <algorithm>
#include "kern/core/dmath.h"
#include <cmath>
#include <cstdlib>
#include <cstring>

#include "kern/game/runtime.h"
#include "kern/game/servo.h"
#include "kern/game/walker.h"
#include "kern/game/walker_policy.h"
#include "kern/core/json.h"
#include "kern/audio/duck_voice.h"
#include "runtime_internal.h"

namespace kern::game {

namespace {

struct DuckLinkDef {
  const char* body;      // MJCF body
  const char* joint;     // MJCF joint ("" for the trunk)
  i32 parent;            // index into kDuckLinks (-1: the trunk)
  Vec3 pos;              // joint position in the home pose (world, metres, soles on the ground)
  Vec3 axis;             // hinge axis in the home pose (world)
  f32 lower, upper;      // radians (MJCF angles)
  f32 home;              // the home (STAND) angle, radians
  f32 mass;              // kg
  Vec3 com;              // centre of mass relative to pos (world axes)
  f32 inertia[6];        // about the centre of mass, world axes: xx yy zz xy xz yz
};
enum DuckHullKind : i32 { kDuckHousing = 0, kDuckSole = 1, kDuckPad = 2, kDuckShell = 3 };
struct DuckHullDef {
  i32 link;
  f32 friction;          // as MuJoCo has the geom's (the MJCF default 1; the soles 1, priority 1)
  i32 kind;              // DuckHullKind: an XL330 housing, a sole, one of the beak's pads, a printed part
  i32 first, count;      // points in kDuckHullPoints (x, y, z), relative to the link's pos (world axes)
  i32 contact;           // a printed part: its row in kDuckShellContacts (MuJoCo's points on flat ground), else -1
};

struct DuckContactDef {
  i32 link;              // a sole: its link; a tyre: its row in kDuckRollers
  const char* geom;      // a sole: its MJCF geom; a tyre: its wheel's joint
  i32 first_point, points;  // in kDuckContactPoints (x, y, z), relative to the link's pos (world axes)
  i32 first_edge, edges;    // in kDuckContactEdges; kDuckContactEdgeStart[first_point + i] is relative to first_edge
  f32 spacing;           // metres
};

struct DuckRollerDef {
  const char* body;      // MJCF body (the ankle with its blade) or the wheel's joint
  const char* joint;     // "" for an ankle replacement, else the free wheel's joint
  i32 ankle;             // the ankle link (kDuckLinks index) it replaces / hangs off
  i32 kind;              // -1 ankle replacement, 0 wheel
  Vec3 pos;              // wheel: its joint relative to the ankle's pos (world axes, home pose)
  Vec3 axis;             // wheel: its axle
  f32 mass;
  Vec3 com;              // relative to its pos (world axes)
  f32 inertia[6];
  i32 first, count;      // wheel: its tyre's hull in kDuckRollerHullPoints
};

struct DuckSiteDef {
  const char* name;
  i32 link;
  Vec3 pos;              // relative to the link's pos (world axes, home pose)
  Vec3 x, y, z;          // the site frame's axes (x = where the camera / ToF looks, z = up)
};

#include "micro_duck_model.inc"
#include "micro_duck_velstand.inc"
#include "micro_duck_self.inc"

constexpr i32 kLinkCount = static_cast<i32>(sizeof kDuckLinks / sizeof kDuckLinks[0]);
// Collision channels (ColliderComponent::category): the soles, the parts that collide only among the
// robot's own (Pollen's class self_collision_only, its contype 2; micro_duck_self.inc) - the lower legs
// (kDuckPartBit) and the battery holder, which meets the lower legs alone (kDuckHolderBit). The probe's
// self_contact (the other tasks' sensor) leaves them out (World::touching_of without kDuckPartBits); its
// part_contact and the walk's self_contacts (the velocity recipe's self_collisions) count them, as
// Pollen's sensor does (its subtree's contacts).
// The XL330 housings that touch the floor carry kDuckHousingBit too (walker_ground_forces finds them by it).
constexpr u32 kDuckHousingBit = 1u << 27, kDuckHolderBit = 1u << 28, kDuckSoleBit = 1u << 29, kDuckPartBit = 1u << 30;
constexpr u32 kDuckPartBits = kDuckPartBit | kDuckHolderBit;
constexpr i32 kJoints = 14;
constexpr i32 kMouthLink = kJoints + 1;  // the beak's lower half on the mouth servo (not in any policy)
static_assert(kLinkCount == kJoints + 2, "trunk, the policy's 14 joints, the mouth");

// Box3D is tuned for objects of 0.1 .. 10 m (docs/physics.md section 1): the duck's 2-4 cm links
// are below that, so Kern builds it at 4x with one conversion factor at the boundary. Froude
// similarity keeps the motion the same: lengths x S, masses x S^3, inertias x S^5, torques and
// servo stiffness x S^4, damping x S^4.5, time x sqrt(S) - and the policy sees real units.
constexpr f32 kDuckScale = kWalkerScale;

// The XL330 servo as trained (BAM "m6" model at the nominal 7.4 V; docs/walker.md section 4):
// stiffness K = V * kt/R * 0.5755 /rad, damping = back-EMF kt^2/R + viscous friction, Coulomb
// friction, and the torque at full duty V * kt/R (training runs without the firmware's current
// limit - microduck_rl scripts/infer_policy.py; with the 1.75 A limit it cannot get up from its back).
constexpr f32 kServoStiffness = 0.554f;   // N*m/rad
constexpr f32 kServoDamping = 0.053f;     // N*m*s/rad
constexpr f32 kServoFriction = 0.0048f;   // N*m
constexpr f32 kServoTorque = 0.963f;     // N*m
constexpr f32 kPosingFriction = 0.1f;    // a limb moved by hand on the posing stage: this share of the hand's strongest turn resists
// The robot's contacts and joint friction are solved as Pollen's simulator solves them (docs/physics.md
// 5a): MuJoCo's contact law and its friction row, with the numbers of the pinned simulator
// (micro_duck_model.inc: kDuckContactSolref ... kDuckWheelDofInvweight, from mujoco_constants.json;
// tools/referenz/vergleich.py checks what Kern runs with against the simulator in the CI).
// MuJoCo's mj_makeImpedance: a row's stiffness K (1/s^2) and damping B (1/s) from solref - (time
// constant, damping ratio), or (-stiffness, -damping) - and the impedance's upper end dmax = solimp[1].
constexpr f32 row_stiffness(const f32 solref[2], const f32 solimp[5]) {
  return solref[0] > 0 ? 1.0f / (solimp[1] * solimp[1] * solref[0] * solref[0] * solref[1] * solref[1]) : -solref[0] / (solimp[1] * solimp[1]);
}
constexpr f32 row_damping(const f32 solref[2], const f32 solimp[5]) { return solref[0] > 0 ? 2.0f / (solimp[1] * solref[0]) : -solref[1] / solimp[1]; }
// A collider that touches as in the simulator: `invweight` is its body's (1/kg, real).
void soft_contact(ColliderComponent& c, f32 invweight) {
  c.soft_mass = 1 / invweight;
  c.soft_stiffness = row_stiffness(kDuckContactSolref, kDuckContactSolimp);
  c.soft_damping = row_damping(kDuckContactSolref, kDuckContactSolimp);
  for (int k = 0; k < 5; ++k) c.soft_impedance[k] = kDuckContactSolimp[k];
}
constexpr f32 kArmature = 0.0018077432831600838f;  // kg*m^2: rotor inertia through the gearbox (BAM m6; the MJCF rounds it to 0.0018)
constexpr f32 kDuckImpactThreshold = 0.12f;  // m/s: from here a touch sounds (plastic tap, footstep)
constexpr f32 kWheelArmature = 0.0001f;  // kg*m^2: a roller wheel's bearing (MJCF passive_joint)

// The solver's own quantities are converted like the robot's (walker.h, kWalkerScale). In real units:
// Box3D's contact softness 60 Hz with a push-out of at most 1.5 m/s (its own tuning - 30 Hz, 3 m/s -
// at scale 4; the damping ratio has no unit), and how stiff it holds a joint's two bodies together
// (JointComponent::constraint_hertz): the servo joints 480 Hz, the roller wheels' bearings 120 Hz.
constexpr f32 kContactHertz = 60.0f, kContactSpeed = 1.5f;
constexpr f32 kServoJointHertz = 480.0f, kWheelJointHertz = 120.0f;

// Timing in real (unscaled) seconds; Kern's simulation runs sqrt(S) slower.
constexpr f32 kControlPeriod = 0.02f;     // the policy runs at 50 Hz
constexpr f32 kActuatorDelay = 0.02f;     // command -> servo latency (training: 15-30 ms)
// Commands (training ranges) and their smoothing on the robot: EMA 0.2 per control tick.
constexpr f32 kMaxForward = 0.4f, kMaxStrafe = 0.3f, kMaxTurn = 1.0f, kCommandAlpha = 0.2f;
// On roller skates (robotd-params pad_axes.rs PadRollerParams, the prototype's roller shaping:
// push harder than it brakes, no strafe, turns capped at 0.3 rad/s) and the forward command's
// acceleration limit after the EMA (robotd-params lib.rs twist_accel: accel_vx 1 m/s^2 in roller
// mode - a roller reversing from full forward to full back in the EMA's quarter second fell over).
constexpr f32 kRollerVxMin = -0.5f, kRollerVxMax = 0.6f, kRollerVyaw = 0.3f, kRollerAccelVx = 1.0f;
constexpr f32 kHeadRange[4] = {1.10f, 1.10f, 1.40f, 0.31f};  // head command limits (training)

// Head sensors (microduck: kinematics/src/tof.rs, tof/, mediad/src/camera.rs).
constexpr int kTofSide = 8;                 // 8 x 8 zones
constexpr f32 kTofFov = 45 * rt::kDegree;   // per axis
constexpr f32 kTofMaxRange = 4.0f;          // VL53L8CX, metres (real)
constexpr f32 kTofRate = 15;                // frames per second (real)
constexpr f32 kTofFloorSafety = 0.85f;      // Reprojector::FLOOR_SAFETY
constexpr f32 kTofMinRange = 0.10f;         // Reprojector::MIN_RANGE_M (horizontal)
// IMX219 behind its M12 lens: 62 degrees across the 16:9 frame's long axis. The camera is mounted a
// quarter turn off (mediad rotate = 90), so the long axis is vertical in the world: upright, the
// picture is 9:16, 62 degrees high and 2 atan(tan 31 x 9/16) = 37.4 degrees wide (the calibrated
// fy gives the same 37.4).
constexpr f32 kCameraLong = 62 * rt::kDegree;
constexpr f32 kCameraAspect = 9.0f / 16.0f;  // width / height, upright
constexpr f32 kFallGravityZ = -0.5f, kFallDebounce = 0.2f;  // robotd's fall verdict (real seconds)
// The mouth (duck-control model.rs): closed -5 deg (held shut against the pads), open 30 deg.
constexpr f32 kMouthClosed = -5 * rt::kDegree, kMouthOpen = 30 * rt::kDegree;
constexpr f32 kHoldingAngle = 2 * rt::kDegree;  // Kern: shut on nothing the beak rests at its pads (0.0 deg); a fold of the sock holds it 8.4-9.9
f32 mouth_target(f32 open) { return kMouthClosed + clamp(std::isfinite(open) ? open : 0.0f, 0.0f, 1.0f) * (kMouthOpen - kMouthClosed); }

const DuckSiteDef* site(const char* name) {
  for (const DuckSiteDef& s : kDuckSites)
    if (std::strcmp(s.name, name) == 0) return &s;
  return nullptr;
}


// A servo joint as its encoder reads it. On the robot and in training the encoder sits at the link,
// behind the gear play (JointComponent::play). Pollen's script for its CPU simulator reads the motor's
// side of the play; a walker fed as that script feeds it (set_walker_script_timing) does the same.
f32 encoder_angle(const physics::World& world, const physics::Joint& joint, bool motor_side) {
  return world.joint_angle(joint) - (motor_side ? world.joint_play_angle(joint) : 0.0f);
}
f32 encoder_speed(const physics::World& world, const physics::Joint& joint, bool motor_side) {
  return motor_side ? world.joint_rotor_speed(joint) : world.joint_speed(joint);
}

i32 link_of_joint(const std::string& name) {
  for (i32 i = 1; i < kLinkCount; ++i)
    if (name == kDuckLinks[i].joint) return i;
  return -1;
}

/// One conversion factor at the Box3D boundary (see kDuckScale).
std::vector<Actor> scaled(std::vector<Actor> v) {
  const f32 s = kDuckScale, s3 = s * s * s, s4 = s3 * s, s5 = s4 * s, rs = std::sqrt(s);
  for (Actor& a : v) {
    a.transform.position = a.transform.position * s;
    if (a.mesh) { a.mesh->size = a.mesh->size * s; a.mesh->radius *= s; a.mesh->height *= s; }
    for (ColliderComponent& c : a.colliders) {
      c.center = c.center * s; c.size = c.size * s; c.radius *= s; c.length *= s;
      for (Vec3& p : c.points) p = p * s;
      if (!c.contact_model.empty()) c.contact_scale = s;
      c.soft_mass *= s3;                // kg
      c.soft_stiffness /= s;            // 1/s^2
      c.soft_damping /= rs;             // 1/s
      c.soft_impedance[2] *= s;         // the impedance's width, a length
    }
    if (a.body) {
      a.body->mass *= s3;
      a.body->center_of_mass = a.body->center_of_mass * s;
      for (f32& i : a.body->inertia) i *= s5;
    }
    for (JointComponent& j : a.joints) {
      j.max_motor_force *= s4;
      j.servo_stiffness *= s4;
      j.servo_damping *= s4 * rs;
      j.servo_friction *= s4;
      j.armature *= s5;
      j.friction *= s4;            // N*m
      j.friction_rate /= rs;       // 1/s
      j.friction_softness /= s5;   // 1/(kg*m^2)
      j.play_armature *= s5;       // kg*m^2
      j.play_damping *= s4 * rs;   // N*m*s/rad
      j.play_stiffness /= s;       // 1/s^2
      j.play_rate /= rs;           // 1/s
      j.play_softness /= s5;       // 1/(kg*m^2)
      j.limit_stiffness /= s;      // 1/s^2
      j.limit_rate /= rs;          // 1/s
      j.limit_softness /= s5;      // 1/(kg*m^2)
      j.constraint_hertz /= rs;  // Hz: per time (sqrt s)
      if (j.servo) j.servo_scale = kDuckScale;
    }
    if (a.controller) {
      a.controller->max_speed *= rs;
      a.controller->camera_distance *= s;
      a.controller->camera_height *= s;
    }
  }
  return v;
}

}  // namespace

const ContactModel* contact_model(const std::string& name) {
  static const std::vector<std::pair<std::string, ContactModel>> models = [] {
    std::vector<std::pair<std::string, ContactModel>> v;
    auto add = [&v](const DuckContactDef& d, bool warp) {
      ContactModel m;
      m.points = Span<const f32>(kDuckContactPoints + 3 * d.first_point, static_cast<std::size_t>(3 * d.points));
      m.edge_start = Span<const u16>(kDuckContactEdgeStart + d.first_point, static_cast<std::size_t>(d.points));
      m.edges = Span<const i16>(kDuckContactEdges + d.first_edge, static_cast<std::size_t>(d.edges));
      m.spacing = d.spacing;
      v.emplace_back(std::string("micro_duck/") + d.geom + kCpuMuJoCoContacts, m);
      // MuJoCo Warp (mujoco_warp 3.8.1 as Pollen's lock has it, collision_primitive.py plane_convex): the
      // points within 1 mm of the deepest one (threshold = max(0, deepest - 1e-3)).
      if (warp) m.band = 0.001f;
      v.emplace_back(std::string("micro_duck/") + d.geom, m);
    };
    // The soles as training has them, checked against MuJoCo Warp itself (tools/referenz: the sole bench
    // in Warp). The tyres keep MuJoCo's own rule until a bench in Warp checks them too: with Warp's rule
    // (up to four points within 1 mm, along the tread as well) roller.onnx skates 0.30 m in 8 s instead
    // of 1.1 m - unchecked, that is not taken on trust.
    for (const DuckContactDef& d : kDuckSoleContacts) add(d, true);
    for (const DuckContactDef& d : kDuckWheelContacts) add(d, false);
    // The trunk's and head's printed parts: Pollen's test scene (MuJoCo on the CPU) collides them;
    // training does not, so there is no Warp rule to follow.
    for (const DuckContactDef& d : kDuckShellContacts) add(d, false);
    return v;
  }();
  for (const auto& m : models)
    if (m.first == name) return &m.second;
  return nullptr;
}

void use_cpu_mujoco_contacts(Level& level) {
  for (Actor& a : level.actors)
    for (ColliderComponent& c : a.colliders)
      if (!c.contact_model.empty() && c.contact_model.find(kCpuMuJoCoContacts) == std::string::npos) c.contact_model += kCpuMuJoCoContacts;
}

void set_walker_world(Level& l) {
  l.world.step_hz = kWalkerStepHz;
  l.world.substeps = kWalkerSubsteps;
  l.world.contact_hertz = kContactHertz / kWalkerSlow;
  l.world.contact_speed = kContactSpeed * kWalkerSlow;
}

ActorId add_micro_duck(Level& l, Vec3 at, bool rollers, bool play, DuckCollisions collisions) {
  std::vector<Actor> parts = micro_duck_actors(rollers, play, collisions);
  const ActorId base = l.next_id;
  for (std::size_t i = 0; i < parts.size(); ++i) {
    Actor a = parts[i];
    a.id = base + static_cast<ActorId>(i);
    if (i == 0) a.transform.position = a.transform.position + at;
    if (a.parent) a.parent = base + a.parent - 1;
    for (JointComponent& j : a.joints)
      if (j.target) j.target = base + j.target - 1;
    l.add(std::move(a));
  }
  set_walker_world(l);
  return base;
}

void vary_micro_duck(Level& level, ActorId trunk, const DuckVariation& v) {
  const f32 S = kDuckScale;
  if (Actor* a = level.find(trunk); a && a->body) {
    a->body->mass *= v.trunk_mass;
    for (f32& k : a->body->inertia) k *= v.trunk_mass;
    a->body->center_of_mass = a->body->center_of_mass + v.trunk_com * S;
  }
  for (std::size_t i = 0; i < std::size(kDuckHeadComLinks); ++i)
    if (Actor* a = level.find(trunk + static_cast<ActorId>(kDuckHeadComLinks[i])); a && a->body)
      a->body->center_of_mass = a->body->center_of_mass + v.head_com[i] * S;
}

namespace {

// The model's own weight (Pollen's MJCF, built with the XL330), and what a robot built with another
// servo weighs differently: the difference sits where the servos sit - each link carries it by the
// servo housings it has (kDuckHulls, the MJCF's xl330 geoms: 15 in all) - as a factor on the link's
// mass and inertia (its centre of mass stays). 1 for the model's own weight.
f32 duck_model_mass() {
  f32 m = 0;
  for (const DuckLinkDef& l : kDuckLinks) m += l.mass;
  return m;
}
f32 duck_build_factor(i32 link, f32 total) {
  if (total <= 0) return 1.0f;
  i32 here = 0, all = 0;
  for (const DuckHullDef& h : kDuckHulls) {
    if (h.kind != kDuckHousing) continue;
    ++all;
    if (h.link == link) ++here;
  }
  if (here == 0 || all == 0) return 1.0f;
  return 1.0f + (total - duck_model_mass()) * static_cast<f32>(here) / static_cast<f32>(all) / kDuckLinks[link].mass;
}
// The links the neck's first joint carries: neck, head and the beak (kDuckLinks' order).
constexpr i32 kNeckLink = 6, kHeadLink = 9;
bool duck_head_link(i32 link) { return (link >= kNeckLink && link <= kHeadLink) || link == kMouthLink; }
f32 duck_head_as_built(f32 total) {
  f32 m = 0;
  for (i32 i = 0; i < kLinkCount; ++i) if (duck_head_link(i)) m += kDuckLinks[i].mass * duck_build_factor(i, total);
  return m;
}
// The same factor for a robot whose head was weighed too (ServoProfile::robot_head): what differs is the head's own
// link's, and the trunk has that much less.
f32 duck_link_factor(i32 link, f32 total, f32 head) {
  const f32 built = duck_build_factor(link, total);
  if (head <= 0 || (link != 0 && link != kHeadLink)) return built;
  const f32 more = head - duck_head_as_built(total);
  return built + (link == 0 ? -more : more) / kDuckLinks[link].mass;
}
// Where the head's own link has its centre of mass for the whole head's to be where it was measured (robot_head_forward, _up).
Vec3 duck_head_shift(const ServoProfile& p, f32 total) {
  if (p.robot_head_forward == 0 && p.robot_head_up == 0) return {0, 0, 0};
  const f32 whole = p.robot_head > 0 ? p.robot_head : duck_head_as_built(total);
  const f32 more = whole / (kDuckLinks[kHeadLink].mass * duck_link_factor(kHeadLink, total, p.robot_head));
  return {p.robot_head_forward * more, 0, p.robot_head_up * more};
}
}  // namespace

f32 duck_build_mass(const ServoProfile& p) {
  if (p.robot_mass > 0) return p.robot_mass;
  return p.robot_mass_max > p.robot_mass_min ? 0.5f * (p.robot_mass_min + p.robot_mass_max) : 0.0f;
}

// The ends of the soles in the home pose (world x, the soles on the ground).
void duck_sole_ends(f32& heel, f32& toe) {
  heel = 1e9f;
  toe = -1e9f;
  for (const DuckHullDef& h : kDuckHulls) {
    if (h.kind != kDuckSole) continue;
    for (i32 k = 0; k < h.count; ++k) {
      const f32 x = kDuckLinks[h.link].pos.x + kDuckHullPoints[(h.first + k) * 3];
      heel = min_of(heel, x);
      toe = max_of(toe, x);
    }
  }
}

DuckBalance duck_balance(const ServoProfile& p) {
  DuckBalance b;
  duck_sole_ends(b.heel, b.toe);
  const f32 total = duck_build_mass(p);
  f32 mass = 0, x = 0, z = 0, trunk = 0;
  for (i32 i = 0; i < kLinkCount; ++i) {
    const f32 m = kDuckLinks[i].mass * duck_link_factor(i, total, p.robot_head);
    if (i == 0) trunk = m;
    const Vec3 shift = i == kHeadLink ? duck_head_shift(p, total) : Vec3{0, 0, 0};
    mass += m;
    x += m * (kDuckLinks[i].pos.x + kDuckLinks[i].com.x + shift.x);
    z += m * (kDuckLinks[i].pos.z + kDuckLinks[i].com.z + shift.z);
  }
  b.com = b.model = x / mass;
  b.height = z / mass;
  b.head_model = duck_head_as_built(total);
  b.head = p.robot_head > 0 ? p.robot_head : b.head_model;
  if (p.robot_toes > 0 && p.robot_mass > 0) {
    b.com = b.heel + p.robot_toes / p.robot_mass * (b.toe - b.heel);
    b.trunk_shift = (b.com - b.model) * mass / trunk;
  }
  return b;
}

bool duck_balance_fits(const ServoProfile& p, std::string* why) {
  auto no = [&](const char* text) { if (why) *why = text; return false; };
  if (!(p.robot_mass > 0)) return no("the whole duck's weight comes first");
  if (!(p.robot_toes > 0)) return no("what the scale shows under the front ends of its soles, in kg");
  if (p.robot_toes >= p.robot_mass) return no("under its front ends stands only a part of the whole weight");
  const DuckBalance b = duck_balance(p);
  if (std::fabs(b.com - b.model) > kDuckBalanceMost) return no("that would put its weight more than 2.5 cm from where a Micro Duck has it: measure again");
  return true;
}

bool duck_head_fits(const ServoProfile& p, std::string* why) {
  const auto no = [&](const char* text) { if (why) *why = text; return false; };
  if (!(p.robot_mass > 0)) return no("the whole duck's weight comes first");
  // (150 g: less than its servos and shell; and the trunk keeps 80 g: its board and battery)
  const f32 trunk = kDuckLinks[0].mass * duck_link_factor(0, p.robot_mass, p.robot_head);
  if (p.robot_head < 0.15f || trunk < 0.08f) return no("a Micro Duck's head does not weigh that: measure again");
  return true;
}
f32 duck_toes_level(f32 mass, f32 toes, f32 lean) {
  if (!(mass > 0) || !(toes > 0)) return 0;
  ServoProfile p;
  p.robot_mass = mass;
  const DuckBalance b = duck_balance(p);
  // The scales carry it at the ends of the soles; seen along gravity those are cos(lean) nearer each other, and the centre
  // of mass, `height` over them, is sin(lean) x height further forward.
  const f32 share = toes / mass, length = b.toe - b.heel;
  return mass * (share - b.height * std::tan(lean) / length);
}

ServoProfile xl330_profile() {
  ServoProfile p;
  p.name = "xl330";
  p.source = "Pollen Robotics microduck_rl: BAM m6 model of the XL330-M288 at 7.4 V";
  p.motor = "xl330-m6";  // (the motor itself: firmware, battery, DC motor, gearbox friction - servo.h)
  p.stiffness = kServoStiffness;
  p.damping = kServoDamping;
  p.friction = kServoFriction;
  p.torque = kServoTorque;
  p.armature = kArmature;
  p.delay = kActuatorDelay;
  // What training draws around it (microduck_rl's randomisation: rotor inertia and the gearbox's
  // friction budget +-10 %, the command's latency 15-30 ms, the battery 6.5-8.2 V with a sag of
  // 0-0.2 V per N*m; microduck_constants.py _BAM_ACTUATOR_KWARGS, microduck_velocity_env_cfg.py).
  p.spread_armature = 0.1f;
  p.spread_friction = 0.1f;
  p.delay_min = 0.015f;
  p.delay_max = 0.030f;
  p.voltage_min = 6.5f;
  p.voltage_max = 8.2f;
  p.voltage_drop_min = 0.0f;
  p.voltage_drop_max = 0.2f;
  return p;
}

namespace {
/// The Micro Duck built with HD-1910 servos, on one fit of the servo: `m` (servo.cpp), the fit's rotor
/// inertia on the joint and the command delay its identification found.
ServoProfile hd1910_duck(const char* name, const char* source, const ServoMotor& m, f32 armature, f32 delay) {
  // Everything from the motor model, which holds the fit; the spring law's values are what that motor
  // gives at its battery, as for the XL330 above: stiffness V x kt/R x the duty per rad, damping
  // back-EMF + viscous, the torque at the PWM limit, the base Coulomb friction.
  ServoProfile p;
  p.name = name;
  p.source = source;
  p.motor = m.name;
  p.stiffness = m.vin * m.kt / m.resistance * m.kp * m.error_gain;
  p.damping = m.kt * m.kt / m.resistance + m.friction_viscous;
  p.friction = m.friction_base;
  p.torque = m.vin * m.max_pwm * m.kt / m.resistance;
  p.armature = armature;
  p.delay = delay;
  // What training draws around it. The servo's own, as xgoduck_rl trains this servo: the gearbox's
  // friction budget x0.9-1.3 (tasks/xgoduck_physics.py SERVO_FRICTION_SCALE_RANGE), the rotor inertia
  // +-10 % (ARMATURE_RANDOMIZATION_RANGE), gear play +-1.5 degrees (robot_walk_backlash.xml, class
  // backlash: range +-0.02618 rad), the command 0-6 physics steps of 5 ms late (delay_min_lag,
  // delay_max_lag; the Micro Duck's own 3-6 lie inside).
  p.friction_scale_min = 0.9f;
  p.friction_scale_max = 1.3f;
  p.spread_armature = 0.1f;
  p.delay_min = 0.0f;
  p.delay_max = 0.030f;
  p.play = 0.026179938779914945f;
  // The battery is the robot's, not the servo's: the Micro Duck's two cells, 6.5-8.2 V with a sag of
  // 0-0.2 V per N*m as Pollen trains them (xl330_profile; the daemon's own scale reads 6.6 V empty,
  // 8.2 V full). The XgoDuck's 7.4-8.0 V would leave a robot on this battery outside what its
  // network has seen for most of a charge.
  const ServoProfile duck = xl330_profile();
  p.voltage_min = duck.voltage_min;
  p.voltage_max = duck.voltage_max;
  p.voltage_drop_min = duck.voltage_drop_min;
  p.voltage_drop_max = duck.voltage_drop_max;
  // The robot's weight. A HD-1910 weighs 21 g (+-2, Feetech's data sheet HD-1910-C001), the XL330 the
  // model is built with 18 g: with its 15 servos the robot weighs at least 45 g more than the model.
  // The replica's builders train on a model of 820 g (kissqy's deployment contract, total_mass_kg 0.82;
  // fanhao375/microduck-replica docs/HD1910-20261014: mating parts and more), which nobody has put on
  // scales yet. Between the two until the built robot is weighed (ServoProfile::robot_mass).
  p.robot_mass_min = duck_model_mass() + 15 * (0.021f - 0.018f);
  p.robot_mass_max = 0.820f;
  return p;
}
}  // namespace

ServoProfile hd1910_profile() {
  // 1910_m6.json: "armature" (kg*m^2 on the joint) and "command_delay" (s).
  return hd1910_duck("hd1910", "LuwuDynamics xgoduck_rl a4c78aa: BAM m6 fit of the HD-1910 (HLS1910, STS3215 firmware) at 7.4 V, P 5",
                     *servo_motor("hd1910-m6"), 0.0017819049974475338f, 0.006005265953265889f);
}

ServoProfile hd1910_b_profile() {
  // roulade/1910_m6.json: "armature" and "command_delay".
  return hd1910_duck("hd1910-b", "LuwuDynamics xgoduck_rl a4c78aa: the second BAM m6 fit of the HD-1910 it carries (params/roulade), at 7.4 V, P 5",
                     *servo_motor("hd1910-m6-b"), 0.0016061152351689203f, 0.0015342180751358608f);
}

bool servo_profile_from_bam_fit(std::string_view name, std::string_view source, std::string_view bam_json, ServoProfile& out, std::string* error) {
  bool plain = !name.empty() && name.size() <= 32;
  for (char c : name) plain = plain && ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-');
  ServoProfile known;
  if (!plain || servo_profile_named(name, known)) {
    if (error) *error = "a servo's name is 1 to 32 lower-case letters, digits and '-', and not one Kern has built in (xl330, hd1910, hd1910-b)";
    return false;
  }
  const std::string n(name), s(source);
  ServoFit fit;
  if (!register_servo_fit(n + "-m6", s, "hd1910", bam_json, fit, error)) return false;
  out = hd1910_duck(n.c_str(), s.c_str(), *fit.motor, fit.armature, fit.command_delay);
  return true;
}

namespace {
constexpr std::string_view kProfileNames[] = {"xl330", "hd1910", "hd1910-b"};
ServoProfile (*const kProfileMakers[])() = {xl330_profile, hd1910_profile, hd1910_b_profile};
}  // namespace

Span<const std::string_view> servo_profile_names() { return Span<const std::string_view>(kProfileNames); }

bool servo_profile_named(std::string_view name, ServoProfile& out) {
  for (std::size_t i = 0; i < std::size(kProfileNames); ++i)
    if (name == kProfileNames[i]) {
      out = kProfileMakers[i]();
      return true;
    }
  return false;
}

ServoProfile built_duck_profile() {
  ServoProfile p = hd1910_profile();
  p.name = std::string(kBuiltDuck);
  // Weighed (docs/kalibrierung.md, "Gewogen"): 782 g with its battery (23.12.2026); taken apart at the head pitch joint
  // (29.12.2026) the head with its bracket 232 g, the rest 547 g. With the neck, which stayed on the body, at what the CAD
  // and its two HD-1910 say (42.8 g) the head as Kern counts it - neck, head, beak - is 275 g. The
  // head balances about 4 mm in front of the beak's axis (Chris, by hand); built with these weights the CAD's head
  // piece has its centre 11 mm in front: the head with its neck goes 5.925 mm back (the_built_duck_weighs_what_the_scale_said).
  // Its height is the CAD's: not measured. No late or filtered readings: nothing here is guessed.
  p.robot_mass = 0.782f;
  p.robot_head = 0.275f;
  p.robot_head_forward = -0.005925f;
  // The gears' friction varies as Pollen's (microduck_velocity_env_cfg.py: JOINT_FRICTION_RANDOMIZATION_RANGE), not as
  // xgoduck_rl's for this servo. The commands come 0 to 6 physics steps late, as xgoduck_rl trains this servo (Chris,
  // 29.12.2026); Pollen's 3 to 6 are the XL330's. This servo's own delay, fitted, is 6 ms (`delay`, the clean robot's):
  // with 3 to 6 the checked duck was none that training had seen. The whole way on the duck's bus is not measured.
  p.delay_min = 0.0f;
  p.delay_max = 0.03f;
  p.friction_scale_min = 0.9f;
  p.friction_scale_max = 1.1f;
  return p;
}

bool duck_robot_named(std::string_view name, ServoProfile& out) {
  if (name != kBuiltDuck) return servo_profile_named(name, out);
  out = built_duck_profile();
  return true;
}

namespace {
/// Forward kinematics in the trunk's frame. kDuckLinks holds the home pose in the world's axes: a
/// link's joint sits at `pos`, turns about `axis`, and its parent comes before it in the table.
/// `angle`: each link's joint angle (MJCF, [0] unused). Gives each link's turn from home and where
/// its joint is (the robot's metres, the trunk's at kDuckLinks[0].pos).
void duck_links(const f32 angle[kLinkCount], Quat turn[kLinkCount], Vec3 at[kLinkCount]) {
  turn[0] = Quat{};
  at[0] = kDuckLinks[0].pos;
  for (i32 i = 1; i < kLinkCount; ++i) {
    const DuckLinkDef& l = kDuckLinks[i];
    const i32 parent = l.parent < 0 ? 0 : l.parent;
    turn[i] = turn[parent] * Quat::axis_angle(l.axis, angle[i] - l.home);
    at[i] = at[parent] + turn[parent].rotate(l.pos - kDuckLinks[parent].pos);
  }
}
}  // namespace

void pose_micro_duck(Level& level, ActorId trunk, const f32 joints[14]) {
  f32 angles[kLinkCount] = {};
  for (i32 i = 1; i < kLinkCount; ++i) {
    const DuckLinkDef& l = kDuckLinks[i];
    angles[i] = i <= kJoints ? clamp(l.home + joints[i - 1], l.lower, l.upper) : l.home;  // (the mouth stays)
  }
  Quat turn[kLinkCount];
  Vec3 at[kLinkCount];
  duck_links(angles, turn, at);
  for (i32 i = 1; i < kLinkCount; ++i) {
    const f32 angle = angles[i];
    Actor* a = level.find(trunk + static_cast<ActorId>(i));
    if (!a || a->joints.empty()) continue;
    a->transform.position = (at[i] - at[0]) * kDuckScale;  // (the level is the robot x kDuckScale)
    a->transform.rotation = quat_to_euler(turn[i]);
    JointComponent& j = a->joints[0];
    j.reference = angle / rt::kDegree;  // the joint reads the MJCF angle in the pose it is built in
    if (i != kMouthLink) j.servo_target = j.reference;
  }
}

void set_micro_duck_servo(Level& level, ActorId trunk, i32 link, const ServoProfile& p) {
  const Actor* t = level.find(trunk);
  Actor* a = level.find(trunk + static_cast<ActorId>(link));
  if (!t || !t->controller || !a || !a->body || link < 0 || link >= kLinkCount) return;
  // Exactly as micro_duck_actors and scaled() build it (the nominal profile gives the same bits).
  const f32 s = kDuckScale, s3 = s * s * s, s4 = s3 * s, s5 = s4 * s, rs = std::sqrt(s);
  const f32* base = kDuckLinks[link].inertia;
  f32 base_mass = kDuckLinks[link].mass;
  if (t->controller->rollers)
    for (const DuckRollerDef& r : kDuckRollers)
      if (r.kind < 0 && r.ankle == link) { base = r.inertia; base_mass = r.mass; }
  // A robot built with this servo weighs differently where its servos sit (duck_build_factor): from
  // the model's numbers each time, so that another profile set later leaves nothing of this one.
  const f32 built = duck_link_factor(link, p.robot_mass, p.robot_head);
  a->body->mass = base_mass * built * s3;
  for (int k = 0; k < 6; ++k) a->body->inertia[k] = base[k] * built * s5;
  if (link == 0) {
    Vec3 com = kDuckLinks[0].com;
    if (p.robot_toes > 0) com.x += duck_balance(p).trunk_shift;
    a->body->center_of_mass = com * s;
    // (where the head's weight sits goes with it: what varies a built duck - vary_micro_duck - comes on top of both)
    if (Actor* head = level.find(trunk + kHeadLink); head && head->body)
      head->body->center_of_mass = (kDuckLinks[kHeadLink].com + duck_head_shift(p, p.robot_mass)) * s;
  }
  for (JointComponent& j : a->joints) {
    if (!j.servo) continue;
    j.armature = p.armature * s5;
    j.servo_motor = p.motor;
    j.servo_scale = kDuckScale;
    j.servo_stiffness = p.stiffness * s4;
    j.servo_damping = p.damping * (s4 * rs);
    j.servo_friction = p.friction * s4;
    j.max_motor_force = p.torque * s4;
    j.servo_voltage = p.voltage;
    j.servo_voltage_drop = p.voltage_drop;
    j.servo_friction_scale = p.friction_scale;
    // (a robot whose battery was drawn from the profile's range: the torque's ceiling at the range's top)
    j.servo_voltage_limit = p.voltage > 0 && p.voltage_max > p.voltage_min ? p.voltage_max : 0.0f;
    if (j.play > 0 && p.play > 0) j.play = p.play / rt::kDegree;  // (a duck built with gear play: this servo's)
  }
}

void set_micro_duck_servos(Level& level, ActorId trunk, const ServoProfile& profile) {
  ServoProfile p = profile;
  p.robot_mass = duck_build_mass(profile);  // (weighed, else the middle of what it may weigh)
  for (i32 link = 0; link < kLinkCount; ++link) set_micro_duck_servo(level, trunk, link, p);
  if (Actor* t = level.find(trunk); t && t->controller) t->controller->servo_delay = p.delay;
}

const char* duck_robot_gait(std::string_view name) { return name == kBuiltDuck ? "alpha" : "velstand"; }

bool set_duck_robot(Level& level, ActorId trunk, std::string_view name) {
  ServoProfile p;
  Actor* t = level.find(trunk);
  if (!t || !t->controller || !duck_robot_named(name, p)) return false;
  t->controller->servos = std::string(name);
  t->controller->gait = duck_robot_gait(name);
  t->controller->actions = name == kBuiltDuck ? "robot" : "training";
  // (another robot: its own weights, nothing of the duck's before)
  const ControllerComponent fresh;
  t->controller->robot_mass = fresh.robot_mass;
  t->controller->robot_head = fresh.robot_head;
  t->controller->robot_head_forward = fresh.robot_head_forward;
  t->controller->robot_head_up = fresh.robot_head_up;
  t->controller->walking_network.clear();
  t->controller->standup_network.clear();
  t->controller->velstand_network.clear();
  set_micro_duck_servos(level, trunk, p);
  return true;
}

bool duck_build_of(const ControllerComponent& k, ServoProfile& out) {
  if (!duck_robot_named(k.servos, out)) return false;
  if (std::isfinite(k.robot_mass)) out.robot_mass = k.robot_mass;
  if (std::isfinite(k.robot_head)) out.robot_head = k.robot_head;
  if (std::isfinite(k.robot_head_forward)) out.robot_head_forward = k.robot_head_forward;
  if (std::isfinite(k.robot_head_up)) out.robot_head_up = k.robot_head_up;
  return true;
}

bool set_duck_build(Level& level, ActorId trunk) {
  const Actor* t = level.find(trunk);
  ServoProfile p;
  if (!t || !t->controller || t->controller->mode != ControlMode::walker || !duck_build_of(*t->controller, p)) return false;
  set_micro_duck_servos(level, trunk, p);
  return true;
}

static_assert(kLinkCount == kMicroDuckLinks);

bool micro_duck_head_link(i32 link) { return duck_head_link(link); }

ActorId micro_duck_trunk_of(const Level& level, ActorId id) {
  for (i32 k = 0; k < kMicroDuckLinks && id > static_cast<ActorId>(k); ++k) {
    const Actor* t = level.find(id - static_cast<ActorId>(k));
    if (t && t->controller && t->controller->mode == ControlMode::walker) return t->id;
  }
  return 0;
}

std::vector<Actor> micro_duck_sock_actors() {
  // A balled-up sock, real size x kWalkerScale: nine 12.5 mm folds of fabric, 5.9 cm high (four on
  // the floor, two on them, three standing on top of each other), each fold tied to its neighbours by
  // a soft spring (Box3D distance joints): it gives under the beak, and what the beak pinches pulls
  // the rest along. 25 g in all (x S^3 in the world).
  // Its shape follows what the beak can do (measured, docs/referenzvergleich.md): at the bottom of
  // Pollen's ground pick the two pads stand upright, their tips 30 to 33 mm above the floor, and close
  // sideways - only what stands higher than that comes between them. And a fold is a cube, not a
  // ball: a ball rolls out of the closing beak, cloth does not.
  const f32 S = kWalkerScale, r = 0.00625f * S, d = 0.0065f * S, h = 0.0107f * S;
  const Vec3 lumps[kSockLumps] = {{-d, -d, r}, {d, -d, r}, {-d, d, r}, {d, d, r}, {0, -d, r + h}, {0, d, r + h},
                                  {0, 0, r + 2 * h}, {0, 0, r + 2 * h + 2 * r}, {0, 0, r + 2 * h + 4 * r}};
  std::vector<Actor> out;
  for (int k = 0; k < kSockLumps; ++k) {
    Actor a;
    a.name = k == 0 ? "Sock" : "Sock Lump";
    a.tags.push_back("sock");
    a.parent = k == 0 ? 0 : 1;
    a.transform.position = k == 0 ? lumps[0] : lumps[k] - lumps[0];
    a.mesh = MeshComponent{};
    a.mesh->shape = Shape::box;
    a.mesh->size = {2 * r, 2 * r, 2 * r};
    a.mesh->collision = false;
    a.mesh->material.color = {0.93f, 0.36f, 0.45f};
    a.mesh->material.roughness = 0.95f;
    a.body = BodyComponent{};
    a.body->mass = 0.025f * S * S * S / kSockLumps;
    ColliderComponent c;
    c.shape = ColliderShape::box;
    c.size = {2 * r, 2 * r, 2 * r};
    c.friction = 1;
    c.surface = "cloth";  // cotton knit: on the beak's TPU, on itself and on the floor its own measured friction (physics::surface_friction)
    c.rolling_resistance = 0.5f;  // a lump of cloth does not roll (round lumps would, and the heap crawls)
    a.colliders.push_back(c);
    for (int m = 0; m < k; ++m) {
      if (length(lumps[k] - lumps[m]) > 0.025f * S) continue;
      JointComponent j;
      j.kind = JointKind::distance;
      j.target = static_cast<ActorId>(m + 1);
      j.collide_connected = true;  // the lumps touch, they do not pass through each other
      j.enable_spring = true;
      j.spring_hertz = 15;
      j.spring_damping = 0.7f;
      a.joints.push_back(j);
    }
    out.push_back(std::move(a));
  }
  return out;
}

namespace {
/// The duck's actors; `named`: each of the links' colliders as it is pushed, with what it is in Pollen's
/// model (micro_duck_collision_set).
std::vector<Actor> build_micro_duck(bool rollers, bool play, DuckCollisions collisions, std::vector<DuckCollider>* named) {
  const bool soles_only = collisions == DuckCollisions::walking, all = collisions == DuckCollisions::all;
  const bool standup = collisions == DuckCollisions::standup;
  // Which of the simulator's models the numbers are of (kDuckLinkInvweight, kDuckDofInvweight).
  const int model = rollers ? 1 : play ? 2 : 0;
  std::vector<Actor> out;  // parent / joint target = index + 1 (the catalog's convention)
  const Vec3 root = kDuckLinks[0].pos;
  auto roller_ankle = [&](i32 link) -> const DuckRollerDef* {
    if (!rollers) return nullptr;
    for (const DuckRollerDef& r : kDuckRollers)
      if (r.kind < 0 && r.ankle == link) return &r;
    return nullptr;
  };
  for (i32 i = 0; i < kLinkCount; ++i) {
    const DuckLinkDef& l = kDuckLinks[i];
    const DuckRollerDef* blade = roller_ankle(i);  // on rollers the ankle carries the blade
    Actor a;
    a.name = i == 0 ? "Micro Duck" : l.joint;  // links are named after their servo joint
    a.transform.position = i == 0 ? l.pos + Vec3{0, 0, rollers ? kDuckRollerRaise : 0.0f} : l.pos - root;
    a.parent = i == 0 ? 0 : 1;  // the links are children of the trunk in the outliner
    a.body = BodyComponent{};
    a.body->mass = blade ? blade->mass : l.mass;
    a.body->center_of_mass = blade ? blade->com : l.com;
    std::memcpy(a.body->inertia, blade ? blade->inertia : l.inertia, sizeof l.inertia);
    a.body->allow_sleep = false;
    a.body->angular_damping = 0;  // MuJoCo bodies have none; the servos damp
    // Its plastic taps when shells and housings touch the floor or each other; the soles step
    // (their colliders below). Soft touches count: the robot is small and light.
    a.body->impact_sound = "builtin:plastic";
    a.body->impact_threshold = kDuckImpactThreshold;
    if (i == 0) {
      ControllerComponent c;
      c.mode = ControlMode::walker;
      c.max_speed = kMaxForward;  // the policy's command range (m/s, real size)
      c.turn_rate = kMaxTurn / rt::kDegree;
      c.boost = false;
      c.jump_speed = 0;
      c.camera_distance = .85f;
      c.camera_height = .45f;
      c.camera_fov = 55;
      c.engine_sound = "builtin:servo";
      c.jump_sound = "";  // its voice is the duck's own synth (robotd sound.rs), not a sample
      a.controller = c;
    } else {
      JointComponent j;
      j.kind = JointKind::hinge;
      j.target = static_cast<ActorId>(l.parent + 1);
      j.axis = l.axis;
      j.enable_limit = true;
      j.lower = l.lower / rt::kDegree;
      j.upper = l.upper / rt::kDegree;
      j.reference = l.home / rt::kDegree;  // built in the home pose, reading the MJCF angle
      j.armature = kArmature;  // the servo's rotor through its gearbox: on the joint, as MuJoCo has it
      j.enable_motor = true;
      j.servo = true;
      j.constraint_hertz = kServoJointHertz;
      j.servo_target = i == kMouthLink ? kMouthClosed / rt::kDegree : j.reference;
      j.servo_stiffness = kServoStiffness;
      j.servo_damping = kServoDamping;
      j.servo_friction = kServoFriction;
      j.max_motor_force = kServoTorque;
      j.servo_motor = "xl330-m6";  // the XL330 itself (servo.h): firmware, battery, motor, gearbox friction
      if (i >= 1 && i <= kJoints) {
        j.servo_invweight = kDuckDofInvweight[model][i - 1];
        // The joint's range as the simulator solves it: MuJoCo's joint limit, a row of the step
        // with the contacts (physics::World::JointSoftLimit) - a servo that presses its joint into
        // the stop is held by the stop, the soles feel nothing of it.
        j.limit_stiffness = row_stiffness(kDuckLimitSolref, kDuckLimitSolimp);
        j.limit_rate = row_damping(kDuckLimitSolref, kDuckLimitSolimp);
        j.limit_softness = kDuckDofInvweight[model][i - 1];
        for (int k = 0; k < 5; ++k) j.limit_impedance[k] = kDuckLimitSolimp[k];
        if (model == 2) {
          // Gear play as training has it: the model's backlash hinge behind this servo.
          j.play = kDuckPlayRange / rt::kDegree;
          j.play_armature = kDuckPlayArmature;
          j.play_damping = kDuckPlayDamping;
          j.play_stiffness = row_stiffness(kDuckPlaySolref, kDuckPlaySolimp);
          j.play_rate = row_damping(kDuckPlaySolref, kDuckPlaySolimp);
          j.play_softness = kDuckPlayInvweight[i - 1];
          for (int k = 0; k < 5; ++k) j.play_impedance[k] = kDuckPlaySolimp[k];
        }
      }
      a.joints.push_back(j);
    }
    // The link as it looks: Pollen's meshes of its parts, merged, in the link's frame (builtin
    // mesh "duck/<MJCF body>", vertex colours from the MJCF materials).
    a.mesh = MeshComponent{};
    a.mesh->shape = Shape::mesh;
    a.mesh->asset = blade ? std::string("duck/roller/") + blade->body : std::string("duck/") + l.body;
    a.mesh->size = {1, 1, 1};
    a.mesh->collision = false;
    a.mesh->material.color = {1, 1, 1};
    a.mesh->material.roughness = .5f;
    // What collides: the soles (friction 1, priority 1) and the XL330 housings (friction 1 on the
    // floor: condim 1, but MuJoCo takes the floor's condim 3 and the larger friction) as in training,
    // the beak's soft pads (what grips), and the trunk's and head's printed parts as Pollen's test
    // scene collides them (what a fallen duck lies and slides on).
    for (const DuckHullDef& h : kDuckHulls) {
      const bool sole = h.kind == kDuckSole;
      if (h.link != i || (blade && sole)) continue;  // the blade has no sole: its wheels touch
      if (soles_only && !sole) continue;
      // All collisions: the soles and the beak (its pads and the lower half's frame: Pollen's jaw_soft
      // body, of which Kern's mouth link is a part) from here, every other part from the part hulls below.
      if (all && !sole && h.kind != kDuckPad && !(h.kind == kDuckShell && i == kMouthLink)) continue;
      // The stand-up recipe's model: its soles and printed parts; its housings are visual only, it has no pads.
      if (standup && (h.kind == kDuckHousing || h.kind == kDuckPad)) continue;
      ColliderComponent c;
      c.shape = ColliderShape::hull;  // MuJoCo collides a mesh geom as its convex hull
      for (i32 k = 0; k < h.count; ++k) {
        const f32* p = kDuckHullPoints + 3 * (h.first + k);
        c.points.push_back({p[0], p[1], p[2]});
      }
      c.friction = h.friction;
      // Every part touches as in the simulator: MuJoCo's contact law, MuJoCo's mix of the two
      // frictions (physics::WorldSettings::mujoco_friction).
      // The beak's pads are not in Pollen's collision model (its training lets the mouth carry a
      // force instead of a thing). What they grip is a thing of Kern's world, light against a servo:
      // they touch it as everything in that world touches, with Box3D's own contact - the lump stops
      // the jaw, and the joint feels it through its rotor in the sub-steps. (With the simulator's
      // law the robot is solved against the lump as if it stood still, and the jaw goes through it.)
      const bool pad = h.kind == kDuckPad;
      if (!pad) soft_contact(c, kDuckLinkInvweight[model][i]);
      if (sole) {
        c.impact_sound = "builtin:plastic_step";
        // FULL_COLLISION (microduck_constants.py): the soles have priority 1, so their friction alone is
        // the contact's - the floor's has no say (MuJoCo: mj_contactParam), and training's friction
        // draw (0.7, 1.3) is the contact's friction itself.
        c.priority = 1;
        // On flat ground it stands on the points MuJoCo finds (contact_model, walker.h).
        for (const DuckContactDef& d : kDuckSoleContacts)
          if (d.link == i) c.contact_model = std::string("micro_duck/") + d.geom;
      }
      else if (pad) c.surface = "tpu";  // the beak's printed pads: on the sock, TPU on cotton
      // A printed part (a shell, the beak's frame, a bearing, the battery): each its own hull, and on
      // flat ground the points MuJoCo finds on it - mostly one, on which a lying head rocks.
      if (h.kind == kDuckShell && h.contact >= 0) c.contact_model = std::string("micro_duck/") + kDuckShellContacts[h.contact].geom;
      if (sole) c.category |= kDuckSoleBit;  // (the walk's self_contacts counts them by it)
      if (h.kind == kDuckHousing) c.category |= kDuckHousingBit;
      if (named) {
        // (a sole and a printed part of the test scene by their MJCF geom, a housing by its mesh)
        const std::size_t cut = c.contact_model.find('/');
        named->push_back({l.body, cut != std::string::npos ? c.contact_model.substr(cut + 1) : pad ? "pad" : h.kind == kDuckHousing ? "xl330" : "", c.category,
                          c.mask, c.friction, c.priority, c.condim == 1 ? 1 : 3});
      }
      a.colliders.push_back(c);
    }
    // Training's collision set (soles_only: only the soles touch the floor, as in Pollen's walking
    // training) and the real robot's body. Pollen's walking model collides three of its parts with one
    // another: the battery holder on the trunk and the two lower legs (robot_walk.xml, class
    // self_collision_only: contype 2, the MJCF's friction 1 - mjlab's FULL_COLLISION leaves them as they
    // are). Kern has exactly those three: they touch one another and nothing else - not the soles, not the
    // floor, not another thing (micro_duck_self.inc; docs/walker.md, self-collision; the CI holds the two
    // sets against each other, tools/referenz/kollisionen.py). MuJoCo's contact law.
    if (soles_only)
      for (const DuckPartHull& h : kDuckPartHulls) {
        if (h.link != i || h.walk == kDuckPartOwn) continue;
        ColliderComponent c;
        c.shape = ColliderShape::hull;
        for (i32 k = 0; k < h.count; ++k) {
          const f32* p = kDuckPartPoints + 3 * (h.first + k);
          c.points.push_back({p[0], p[1], p[2]});
        }
        c.friction = h.friction;
        soft_contact(c, kDuckLinkInvweight[model][i]);
        // The battery holder meets the lower legs (its hull spans the battery and the hip servos beside
        // it), the lower legs meet it and each other.
        c.category = h.walk == kDuckPartWalkOnly ? kDuckHolderBit : kDuckPartBit;
        c.mask = h.walk == kDuckPartWalkOnly ? kDuckPartBit : kDuckPartBits;
        c.impact_sound = "";
        if (named) named->push_back({l.body, h.mesh, c.category, c.mask, c.friction, c.priority, c.condim == 1 ? 1 : 3});
        a.colliders.push_back(c);
      }
    // All collisions (Pollen's robot_allcollisions.xml, the velstand recipe's robot): every printed part and
    // housing as its own hull touches the floor and the robot, with the MJCF's friction (the default 1) and
    // MuJoCo's contact law; the housings condim 1, as Pollen's name_servo_collision_geoms names them and
    // FULL_COLLISION sets it - they grip the floor and a printed part (the pair's condim is the larger),
    // and slide on one another. The battery holder keeps its class self_collision_only (contype 2): no
    // other geom of that model has the bit, so it meets nothing. On flat ground each part stands on the
    // points Box3D finds for its hull (the test scene's contact points are for that scene's parts).
    if (all)
      for (const DuckPartHull& h : kDuckPartHulls) {
        if (h.link != i) continue;
        ColliderComponent c;
        c.shape = ColliderShape::hull;
        for (i32 k = 0; k < h.count; ++k) {
          const f32* p = kDuckPartPoints + 3 * (h.first + k);
          c.points.push_back({p[0], p[1], p[2]});
        }
        c.friction = 1;
        const bool housing = std::strcmp(h.mesh, "xl330") == 0;
        if (housing) c.condim = 1;
        if (housing) c.category |= kDuckHousingBit;
        soft_contact(c, kDuckLinkInvweight[model][i]);
        if (h.walk == kDuckPartWalkOnly) {
          c.category = kDuckHolderBit;
          c.mask = 0;
        }
        c.impact_sound = "";
        if (named) named->push_back({l.body, h.mesh, c.category, c.mask, c.friction, c.priority, c.condim == 1 ? 1 : 3});
        a.colliders.push_back(c);
      }
    if (soles_only || all)
      for (const auto& pair : kDuckPartNever) {
        // the pairs of links that never touch (jointed ones never do: Box3D's own rule)
        if (pair[0] != i || kDuckLinks[pair[1]].parent == i || kDuckLinks[i].parent == pair[1]) continue;
        JointComponent nc;
        nc.kind = JointKind::no_collision;
        nc.target = static_cast<ActorId>(pair[1] + 1);
        a.joints.push_back(nc);
      }
    // The beak's lower half is a part of Pollen's jaw_soft body: it never touches what that body never
    // touches - the neck's bracket it lies in (Pollen's exclude) and the head's yaw link, its parent there.
    if (all && i == kMouthLink)
      for (const auto& pair : kDuckPartNever) {
        if (pair[1] != kDuckLinks[i].parent) continue;
        JointComponent nc;
        nc.kind = JointKind::no_collision;
        nc.target = static_cast<ActorId>(pair[0] + 1);
        a.joints.push_back(nc);
      }
    // The trunk's and the head's printed parts (battery, shells, the beak's frame) enclose their
    // neighbours' servos and brackets: those links never touch their own robot but where they are
    // jointed (Pollen's MJCF excludes the beak from the neck's bracket it lies in). The legs' parts
    // touch the robot as any part does - one leg stops the other, as in Pollen's test scene.
    // (Pollen's all-collisions model has no such rule: there its parts are hulls of their own, and none
    // overlaps another link's at home - micro_duck_self.inc.)
    const bool encloses = std::strcmp(l.body, "trunk_base") == 0 || std::strcmp(l.body, "jaw_soft") == 0 || i == kMouthLink;
    if (collisions == DuckCollisions::scene && encloses)
      for (i32 k = 0; k < kLinkCount; ++k) {
        if (k == i || kDuckLinks[k].parent == i || kDuckLinks[i].parent == k) continue;
        JointComponent nc;
        nc.kind = JointKind::no_collision;
        nc.target = static_cast<ActorId>(k + 1);
        a.joints.push_back(nc);
      }
    out.push_back(std::move(a));
  }
  if (rollers) {
    // The four free wheels (rollers model): a hinge with nothing driving it (bearing armature
    // 0.0001 kg m^2), the tyre's hull touching the floor (MuJoCo default friction 1).
    i32 wheel = 0;  // (kDuckWheelInvweight, kDuckWheelDofInvweight: in kDuckRollers' order of wheels)
    for (const DuckRollerDef& r : kDuckRollers) {
      if (r.kind != 0) continue;
      Actor wa;
      wa.name = r.joint;
      wa.transform.position = kDuckLinks[r.ankle].pos + r.pos - root;
      wa.parent = 1;
      wa.body = BodyComponent{};
      wa.body->mass = r.mass;
      wa.body->center_of_mass = r.com;
      std::memcpy(wa.body->inertia, r.inertia, sizeof r.inertia);
      wa.body->allow_sleep = false;
      wa.body->angular_damping = 0;
      wa.body->impact_sound = "";
      wa.mesh = MeshComponent{};
      wa.mesh->shape = Shape::mesh;
      wa.mesh->asset = std::string("duck/roller/") + r.joint;
      wa.mesh->collision = false;
      wa.mesh->material.roughness = .6f;
      JointComponent j;
      j.kind = JointKind::hinge;
      j.target = static_cast<ActorId>(r.ankle + 1);
      j.axis = r.axis;
      j.armature = kWheelArmature;  // (MJCF passive_wheel: on the joint)
      j.constraint_hertz = kWheelJointHertz;
      // The bearing's friction as the simulator solves it (MuJoCo's frictionloss at the wheel
      // joints' own solref and solimp; the row's impedance at rest is solimp[0]).
      j.friction = kDuckBearingFriction;
      j.friction_rate = row_damping(kDuckBearingSolref, kDuckBearingSolimp);
      j.friction_softness = (1 - kDuckBearingSolimp[0]) / kDuckBearingSolimp[0] * kDuckWheelDofInvweight[wheel];
      wa.joints.push_back(j);
      ColliderComponent c;
      c.shape = ColliderShape::hull;
      for (i32 k = 0; k < r.count; ++k) {
        const f32* p = kDuckRollerHullPoints + 3 * (r.first + k);
        c.points.push_back({p[0], p[1], p[2]});
      }
      c.friction = 1.0f;
      // The tyre on the floor as the simulator has it: MuJoCo's contact law, on the points it finds.
      soft_contact(c, kDuckWheelInvweight[wheel]);
      for (const DuckContactDef& d : kDuckWheelContacts)
        if (&kDuckRollers[d.link] == &r) c.contact_model = std::string("micro_duck/") + d.geom;
      wa.colliders.push_back(c);
      out.push_back(std::move(wa));
      ++wheel;
    }
    out[0].controller->rollers = true;
    out[0].name = "Micro Duck (Rollers)";
  }
  return scaled(std::move(out));
}
}  // namespace

std::vector<Actor> micro_duck_actors(bool rollers, bool play, DuckCollisions collisions) { return build_micro_duck(rollers, play, collisions, nullptr); }

DuckCollisionSet micro_duck_collision_set(bool play, DuckCollisions collisions) {
  DuckCollisionSet set;
  const std::vector<Actor> parts = build_micro_duck(false, play, collisions, &set.colliders);
  // Two links with a joint between them never collide: a servo's hinge (Box3D's rule for jointed
  // bodies, MuJoCo's for parent and child) or the joint that says so (JointKind::no_collision).
  for (i32 i = 0; i < kLinkCount; ++i)
    for (const JointComponent& j : parts[static_cast<std::size_t>(i)].joints)
      if (j.target >= 1 && j.target <= static_cast<ActorId>(kLinkCount)) set.never.push_back({kDuckLinks[i].body, kDuckLinks[j.target - 1].body});
  return set;
}

// ---------------------------------------------------------------------------
// the policy

void micro_duck_policy(const f32 observation[61], f32 action[14]) {
  // rsl_rl's exported actor: (obs - mean) / divisor, then 512 / 256 / 128 ELU layers and a linear
  // output (ONNX Gemm with transB: y = W x + b, W stored [out][in]).
  static_assert(kVelstandDims[0] == 61 && kVelstandDims[4] == 14, "velstand: 61 observations, 14 actions");
  f32 a[512], b[512];
  for (int i = 0; i < 61; ++i) a[i] = (observation[i] - kVelstandMean[i]) / kVelstandDiv[i];
  const f32* const weights[] = {kVelstandW0, kVelstandW1, kVelstandW2, kVelstandW3};
  const f32* const biases[] = {kVelstandB0, kVelstandB1, kVelstandB2, kVelstandB3};
  f32* in = a;
  f32* out = b;
  for (int layer = 0; layer < 4; ++layer) {
    const int n_in = kVelstandDims[layer], n_out = kVelstandDims[layer + 1];
    const f32* w = weights[layer];
    for (int o = 0; o < n_out; ++o) {
      f32 sum = biases[layer][o];
      const f32* row = w + static_cast<std::size_t>(o) * static_cast<std::size_t>(n_in);
      for (int i = 0; i < n_in; ++i) sum += row[i] * in[i];
      out[o] = layer < 3 ? (sum > 0 ? sum : kern::dm::expm1(sum)) : sum;  // ELU (alpha 1)
    }
    std::swap(in, out);
  }
  for (int i = 0; i < 14; ++i) action[i] = in[i];
}

WalkerPolicy builtin_velstand_policy() {
  WalkerPolicy p;
  p.file = "velstand.onnx";
  p.dims.assign(std::begin(kVelstandDims), std::end(kVelstandDims));
  p.mean.assign(std::begin(kVelstandMean), std::end(kVelstandMean));
  p.div.assign(std::begin(kVelstandDiv), std::end(kVelstandDiv));
  p.weights = {{std::begin(kVelstandW0), std::end(kVelstandW0)}, {std::begin(kVelstandW1), std::end(kVelstandW1)},
               {std::begin(kVelstandW2), std::end(kVelstandW2)}, {std::begin(kVelstandW3), std::end(kVelstandW3)}};
  p.biases = {{std::begin(kVelstandB0), std::end(kVelstandB0)}, {std::begin(kVelstandB1), std::end(kVelstandB1)},
              {std::begin(kVelstandB2), std::end(kVelstandB2)}, {std::begin(kVelstandB3), std::end(kVelstandB3)}};
  return p;
}

namespace {

// ---------------------------------------------------------------------------
// the robot's policy set and its daemon's controller (pollen-robotics/microduck robotd/src/control.rs,
// robotd-params): which network drives, with which command, at which action scale

// Action scale and target filter. robotd runs the real robot at 0.9 (0.8 on rollers) with a first-
// order low-pass on the targets (head 0.5, legs 0.7): sim-to-real tuning for the hardware. Kern
// simulates the training physics, so it runs each network as it was trained (mjlab
// JointPositionAction scale 1, no filter) and keeps the set's own action_scale (roller, crouch:
// 0.8). Measured: the kicks fall over at 0.9 + low-pass and stand at 1.0 without it.
constexpr f32 kActionScaleWalk = 1.0f, kActionScaleRoller = 0.8f;
constexpr f32 kStandingActionScale = 1.0f;
constexpr f32 kHeadLowpass = 1.0f, kLegsLowpass = 1.0f;            // 1 = pass-through
// The robot's daemon (robotd-params: action_scale 0.9 walking, head_lowpass 0.5, legs_lowpass 0.7),
// selectable per walker (ControllerComponent::actions = "robot"). That is how Pollen runs Pollen's
// networks on Pollen's robot. A network Kern's Lehrer trained (its metadata says so: "lehrer")
// runs on the robot as it was trained - scale 1, no filter: the twin trains what the robot runs, and
// a filter the network never met changes the gait it learned (the replica's builders measured it on
// their HD-1910 ducks: at scale 0.83 the stance knee no longer straightens; docs/roboter.md).
constexpr f32 kRobotActionScaleWalk = 0.9f, kRobotHeadLowpass = 0.5f, kRobotLegsLowpass = 0.7f;
constexpr f32 kStandingThreshold = 0.05f;                          // DEFAULT_STANDING_THRESHOLD (twist)
constexpr f32 kChainWindow = 0.15f;                                // CHAIN_WINDOW
// robotd's pick-up watch (duck-control pickup.rs Thresholds::default, PAUSE_POSE, PAUSE_RAMP;
// robotd-params [pickup], on by default): pause above 0.8 for 5 ticks, resume below 0.35 for 4 ticks
// once the pause is 300 ms old; a paused robot ramps in 300 ms to the walking policy's own average
// stance (offsets from home, policy order).
constexpr f32 kPickupPauseAbove = 0.8f, kPickupResumeBelow = 0.35f, kPickupMinPause = 0.3f, kPickupRamp = 0.3f;
constexpr i32 kPickupPauseTicks = 5, kPickupResumeTicks = 4;
constexpr f32 kPickupPausePose[14] = {0.0f, -0.100f, 0.038f, -0.145f, 0.044f, -0.096f, 0.008f, 0.0f, 0.0f,
                                      0.0f, 0.100f, -0.038f, 0.145f, -0.044f};
// robotd's limp-fall, its landing, the pose back to standing and the stand-up watch (robotd-params
// lib.rs SafetyParams::default, duck-control fall.rs FallPredictorConfig::default and safety.rs
// gain_limp; pollen-robotics/microduck @ 600d123). Gains are the firmware's P gain: the policy's 200
// (robotd-params gain; the servo model's kp), 50 while it falls, 160 while it is posed.
constexpr f32 kPolicyGain = 200, kLimpGain = 50, kLimpPoseGain = 160;
constexpr f32 kLimpTiltZ = -0.90f, kLimpPredictZ = -0.5f;          // gravity z: 26 degrees of tilt; "will be fallen"
constexpr f32 kLimpLookahead = 0.3f, kLimpDebounce = 0.06f, kLimpArm = 0.2f;
constexpr f32 kLimpStillRate = 1.0f, kLimpStill = 0.2f, kLimpMax = 1.5f, kLimpPose = 0.6f;  // rad/s, s
constexpr f32 kStandUpTimeout = 3.0f, kStandUpResume = 1.0f;       // limp_fall_standup_ms, _resume_ms
constexpr i32 kStandUpRetries = 3;
constexpr f32 kResetAfterPause = 0.2f;                             // main.rs RESET_AFTER_PAUSE
constexpr f32 kActuatorTravel = 3.14159265f;                       // safety.rs ACTUATOR_MIN / MAX (rad)
// Kern: robotd leaves the beak to the operator's trigger during a ground pick. The controller opens
// it on the way down and bites as the beak arrives at the bottom (kPickBeakOpen, kPickBeakClose in
// walker.h; docs/walker.md section 12).
constexpr f32 kPickOpen = kPickBeakOpen;
constexpr f32 kPickClose = kPickBeakClose;

using SkillDef = WalkerMove;  // (runtime_internal.h)
// WalkerBrain::skill from here on: a motion the level taught (GameWorld::learned_), not one of the set.
constexpr i32 kLearnedBase = 1 << 16;
struct PhaseDef {
  std::string file;
  f32 period = 4, end_phase = 0.7f, action_scale = 1;
};
struct PolicySet {
  std::vector<SkillDef> skills;   // episodic, constant command, in the manifest's order (priority)
  PhaseDef pick, crouch;          // phase-encoded: the ground pick, and the crouch on rollers
  std::string sitstand = "alpha_sitstand.onnx";
  f32 ramp_s = 2, rise_s = 1;     // DEFAULT_SITSTAND_RAMP_S / RISE_S, or the set's
};

PolicySet& policy_set() {
  static PolicySet set = [] {
    PolicySet out;
    out.pick = {"alpha_ground_pick.onnx", 4, 0.7f, 1.0f};
    out.crouch = {"roller_crouch.onnx", 3, 0.7f, 0.8f};
    json::Value m;
    if (!json::parse(micro_duck_manifest(), m)) return out;
    for (const json::Value& p : m["policies"].items()) {
      const std::string file = p["file"].as_string(), kind = p["kind"].as_string(), mode = p["mode"].as_string();
      const json::Value& cmd = p["command"];
      std::string name = p["name"].is_string() ? p["name"].as_string() : file.substr(0, file.rfind('.'));
      if (kind == "scripted" && cmd["encoding"].as_string() == "posture_flag") {
        out.sitstand = file;
        if (p["ramp_s"].is_number()) out.ramp_s = static_cast<f32>(p["ramp_s"].as_number());
        if (p["unwind_s"].is_number()) out.rise_s = static_cast<f32>(p["unwind_s"].as_number());
      } else if (kind == "episodic" && cmd["encoding"].as_string() == "phase") {
        PhaseDef d{file, static_cast<f32>(cmd["period_s"].as_number(4)), static_cast<f32>(cmd["end_phase"].as_number(0.7)),
                   static_cast<f32>(p["action_scale"].as_number(mode == "roller" ? 0.8 : 1.0))};
        (mode == "roller" ? out.crouch : out.pick) = d;
      } else if (kind == "episodic" && p["duration_s"].is_number()) {
        SkillDef d;
        d.name = name;
        d.file = file;
        d.duration = static_cast<f32>(p["duration_s"].as_number());
        d.chain = p["chain"].as_bool();
        if (p["action_scale"].is_number()) d.action_scale = static_cast<f32>(p["action_scale"].as_number());
        // A constant command (command.value) and the unwind after it (unwind_s with command.idle).
        const json::Value& value = cmd["value"], &idle = cmd["idle"];
        for (int i = 0; i < 3; ++i) {
          if (value.is_array() && value.items().size() > static_cast<std::size_t>(i)) d.command[i] = static_cast<f32>(value.items()[i].as_number());
          if (idle.is_array() && idle.items().size() > static_cast<std::size_t>(i)) d.unwind[i] = static_cast<f32>(idle.items()[i].as_number());
        }
        if (p["unwind_s"].is_number()) d.unwind_s = static_cast<f32>(p["unwind_s"].as_number());
        out.skills.push_back(std::move(d));
      }
    }
    // Kern's own move, trained in Kern (docs/lehrer.md): the jump runs like Pollen's kicks - a hard
    // swap to its network, then back after the episode. (A level whose Lehrer trained a jump of its
    // own brings it as a learned motion "jump".) No network for it ships at present: the one trained
    // before the comparison with Pollen's simulator falls over on landing in the right physics
    // (kern/policies/README.md); without a network the move answers "jump.onnx is not loaded".
    SkillDef jump;
    jump.name = "jump";
    jump.file = "jump.onnx";
    jump.duration = kJumpSeconds;
    jump.action_scale = 1.0f;
    jump.phase_slot = kJumpPhaseSlot;
    jump.period = kJumpSeconds;
    out.skills.push_back(std::move(jump));
    return out;
  }();
  return set;
}

i32 skill_index(std::string_view name) {
  const PolicySet& set = policy_set();
  for (std::size_t i = 0; i < set.skills.size(); ++i)
    if (set.skills[i].name == name) return static_cast<i32>(i);
  return -1;
}

template <class W>
const char* move_blocked(const W& w) {
  using Sit = decltype(w.sit);
  if (w.pick_phase >= 0) return "a ground pick is running";
  if (w.skill >= 0) return "a scripted move is already running";
  if (w.sit == Sit::sitting) return "the robot is sitting - stand it up first";
  if (w.sit == Sit::rising) return "the robot is standing up";
  return nullptr;
}

}  // namespace

bool is_walker_move(std::string_view name) {
  return name == "sit" || name == "pick" || name == "ground_pick" || name == "crouch" || skill_index(name) >= 0;
}

void GameWorld::learn_motions() {
  learned_.clear();
  for (const MotionAsset& m : level_.motions) {
    if (!m.onnx || m.onnx->empty()) continue;  // still to be taught
    auto net = std::make_shared<WalkerPolicy>();
    std::string why;
    const bool read = parse_onnx_policy(Span<const u8>(reinterpret_cast<const u8*>(m.onnx->data()), m.onnx->size()), *net, &why);
    if (!read || net->dims.empty() || net->dims.front() != 61 || net->dims.back() != kJoints) {
      events_.push_back("Motion \"" + m.name + "\": its network is not one the robot runs" + (why.empty() ? std::string() : " (" + why + ")"));
      continue;
    }
    net->file = m.name + ".onnx";
    // Like Kern's jump: its network alone for its length, the move's phase in the jump's slots
    // (what the Lehrer trains a motion with: lehrer/motion.cpp).
    auto move = std::make_unique<WalkerMove>();
    move->name = m.name;
    move->file = net->file;
    move->duration = move->period = m.duration;
    move->action_scale = 1.0f;
    move->phase_slot = kJumpPhaseSlot;
    move->net = std::move(net);
    learned_.push_back(std::move(move));
  }
}

const WalkerMove& GameWorld::walker_move(i32 index) const {
  return index >= kLearnedBase ? *learned_[static_cast<std::size_t>(index - kLearnedBase)] : policy_set().skills[static_cast<std::size_t>(index)];
}

std::string GameWorld::walker_skill(ActorId id, std::string_view name) {
  WalkerBrain* w = walker_brain(id);
  if (!w) return "no such robot";
  using Sit = WalkerBrain::Sit;
  const PolicySet& set = policy_set();
  if (name == "sit") {  // Controller::sit_toggle
    if (w->pick_phase >= 0) return "a ground pick is running";
    if (w->skill >= 0) return "a scripted move is already running";
    if (!walker_policy(set.sitstand)) return set.sitstand + " is not loaded";
    if (w->sit == Sit::up) { w->sit = Sit::sitting; w->sit_settle = set.ramp_s; return ""; }
    if (w->sit == Sit::sitting && w->sit_settle > 0) return "still sitting down";
    if (w->sit == Sit::sitting) { w->sit = Sit::rising; w->sit_remaining = set.rise_s; return ""; }
    return "already standing up";
  }
  if (name == "pick" || name == "ground_pick" || name == "crouch") {  // Controller::start_ground_pick
    const PhaseDef& d = w->rollers ? set.crouch : set.pick;
    if (!walker_policy(d.file)) return d.file + " is not loaded";
    if (const char* why = move_blocked(*w)) return why;
    w->pick_phase = 0;
    if (!w->rollers && w->kern_extras) w->mouth_open = 0;  // Kern: shut on the way down; opens at the bottom, then bites
    return "";
  }
  i32 index = -1;  // Controller::start_skill
  // What the level taught comes first: its own "jump" runs in place of the robot's.
  for (std::size_t i = 0; i < learned_.size() && index < 0; ++i)
    if (learned_[i]->name == name) index = kLearnedBase + static_cast<i32>(i);
  if (index < 0) index = skill_index(name);
  if (index < 0) return "no such move";
  const SkillDef& d = walker_move(index);
  if (!d.net && !walker_policy(d.file)) return d.file + " is not loaded";
  if (w->skill == index && d.chain && !w->skill_unwinding) { w->skill_chain = kChainWindow; return ""; }
  if (const char* why = move_blocked(*w)) return why;
  w->skill = index;
  w->skill_unwinding = false;
  w->skill_remaining = d.duration;
  w->skill_chain = 0;
  return "";
}

bool GameWorld::walker_mouth(ActorId id, f32 open) {
  bool any = false;
  for (auto& w : walkers_)
    if (!id || w->actor == id) { w->mouth_open = clamp(open, 0.0f, 1.0f); any = true; }
  return any;
}

std::vector<GameWorld::WalkerJoint> GameWorld::walker_joints(ActorId id) const {
  std::vector<WalkerJoint> out;
  const WalkerBrain* w = walker_brain(id);
  if (!w) return out;
  for (i32 j = 0; j <= kJoints; ++j) {
    const SimJoint* sj = j < kJoints ? w->joint[j] : w->mouth;
    if (!sj) continue;
    const DuckLinkDef& l = kDuckLinks[j + 1];
    out.push_back({l.joint, physics_.joint_angle(sj->joint), l.lower, l.upper});
  }
  return out;
}

std::string GameWorld::walker_said(ActorId id) const {
  const WalkerBrain* w = walker_brain(id);
  return w ? w->said : std::string();
}

std::string GameWorld::walker_driving(ActorId id) const {
  const WalkerBrain* w = walker_brain(id);
  return w ? w->driving : std::string();
}

std::string GameWorld::walker_network_file(ActorId id) const {
  const WalkerBrain* w = walker_brain(id);
  return w ? w->net_file : std::string();
}

// ---------------------------------------------------------------------------
// walkers in the game

void GameWorld::create_walkers() {
  walkers_.clear();
  for (const Actor& a : level_.actors) {
    if (!a.controller || a.controller->mode != ControlMode::walker) continue;
    auto body = body_of_actor_.find(a.id);
    if (body == body_of_actor_.end()) continue;
    auto w = std::make_unique<WalkerBrain>();
    w->actor = a.id;
    w->trunk = body->second->body;
    i32 found = 0;
    for (auto& sj : joints_) {
      if (!sj->servo || sj->kind != JointKind::hinge) continue;
      const Actor* ja = level_.find(sj->actor);
      bool mine = false;  // a link of this walker: the walker is one of its ancestors
      for (const Actor* p = ja; p && !mine; p = level_.find(p->parent)) mine = p->id == a.id;
      if (!mine) continue;
      const i32 link = link_of_joint(ja->name);
      if (link == kMouthLink) w->mouth = sj.get();
      else if (link > 0 && !w->joint[link - 1]) { w->joint[link - 1] = sj.get(); ++found; }
    }
    w->bodies[0] = w->trunk;
    for (i32 j = 0; j < kJoints; ++j) if (w->joint[j]) w->bodies[j + 1] = w->joint[j]->b;
    if (w->mouth) w->bodies[kMouthLink] = w->mouth->b;
    if (found != kJoints) {
      events_.push_back("Walker \"" + a.name + "\" needs the Micro Duck's 14 servo joints - it stands still");
      continue;
    }
    const f32 hz = clamp(level_.world.step_hz, 15.0f, 480.0f), slow = std::sqrt(kDuckScale);
    w->autonomous = a.controller->autonomous;
    // Its own voice: the robot seeds it with sha256 of its serial; a Kern duck with its name and id.
    w->voice_seed = audio::duck_seed_from_id(a.name + "#" + std::to_string(a.id));
    w->voice_rng = w->voice_seed | 1u;
    w->rollers = a.controller->rollers;
    w->servos = a.controller->servos;
    w->walking_network = a.controller->walking_network;
    w->standup_network = a.controller->standup_network;
    w->velstand_network = a.controller->velstand_network;
    if (ServoProfile robot; duck_robot_named(w->servos, robot)) w->imu_median = robot.sensor_filter > 0;
    // (a robot without a velstand of its own walks on its pair: walker_has_network)
    w->alpha_gait = a.controller->gait == "alpha" || !walker_has_network(w->servos, "velstand.onnx");
    w->robot_actions = a.controller->actions == "robot";
    w->kern_extras = a.controller->kern_extras;
    w->pickup_watch = a.controller->pickup == "on" ? WalkerBrain::PickupWatch::on : a.controller->pickup == "off" ? WalkerBrain::PickupWatch::off : WalkerBrain::PickupWatch::automatic;
    w->decimation = max_of(1, static_cast<i32>(std::lround(kControlPeriod * slow * hz)));
    w->delay = max_of(0, static_cast<i32>(std::lround(a.controller->servo_delay * slow * hz)));
    if (std::fabs(static_cast<f32>(w->decimation) / hz - kControlPeriod * slow) > 1e-4f)
      events_.push_back("Walker \"" + a.name + "\": its policy runs at 50 Hz on a " + std::to_string(static_cast<int>(kWalkerStepHz)) +
                        " Hz physics step - set World Settings > Step Rate to " + std::to_string(static_cast<int>(kWalkerStepHz)));
    for (i32 j = 0; j < kJoints; ++j) {
      // Its servos hold the pose it is built in: home, or what pose_micro_duck laid out.
      w->target[j] = kDuckLinks[j + 1].home;
      const Actor* link = level_.find(a.id + static_cast<ActorId>(j + 1));
      if (link && !link->joints.empty() && link->joints[0].servo) {
        const f32 built = link->joints[0].reference * rt::kDegree;
        if (std::fabs(built - kDuckLinks[j + 1].home) > 1e-5f) w->target[j] = built;
      }
    }
    w->pending.assign(static_cast<std::size_t>(w->delay + 1), std::vector<f32>(w->target, w->target + kJoints));
    walkers_.push_back(std::move(w));
  }
}

bool GameWorld::set_walker_script_timing(ActorId id, bool on) {
  WalkerBrain* w = walker_brain(id);
  if (!w) return false;
  w->script_timing = on;
  return true;
}

bool GameWorld::set_walker_gait(ActorId id, std::shared_ptr<const WalkerPolicy> net) {
  WalkerBrain* w = walker_brain(id);
  if (!w) return false;
  w->gait = std::move(net);
  return true;
}

bool GameWorld::set_walker_external(ActorId id, bool on) {
  WalkerBrain* w = walker_brain(id);
  if (!w) return false;
  w->external = on;
  return true;
}

bool GameWorld::set_walker_lag(ActorId id, i32 steps) {
  WalkerBrain* w = walker_brain(id);
  if (!w) return false;
  w->lag = steps < 0 ? -1 : min_of(steps, w->delay);
  return true;
}

void GameWorld::hold_walker_pose(WalkerBrain& w) {
  for (i32 j = 0; j < kJoints; ++j) w.pose_hold[j] = physics_.joint_angle(w.joint[j]->joint);
  if (w.mouth) w.pose_mouth_hold = physics_.joint_angle(w.mouth->joint);
  w.pose_servo = false;
  for (const physics::Body b : w.bodies) {
    if (!b.valid()) continue;
    physics_.set_linear_velocity(b, {});
    physics_.set_angular_velocity(b, {});
  }
}

bool GameWorld::set_walker_pose_edit(ActorId id, bool on) {
  WalkerBrain* w = walker_brain(id);
  if (!w) return false;
  if (w->pose_edit != on) {
    // Authoring is not an idle policy: stop all velocities and hold the physical
    // hinge angles where the user left them. Normal play and the PPO servo model
    // are untouched. Box3D's revolute joint limits stay enabled throughout.
    w->pose_edit = on;
    // (Kinematic, not fixed: the trunk stays where it is put, and set_walker_pose_body can move it.)
    physics_.set_body_type(w->trunk, on ? physics::BodyType::kinematic : physics::BodyType::dynamic);
    // A pose is the servos' angles: while posing the gear play is taken out, the hand sets the servo
    // itself (and the hold's and the hand's friction act on the joint, not past a loose gear).
    for (i32 j = 0; j <= kJoints; ++j) {
      SimJoint* sj = j == kJoints ? w->mouth : w->joint[j];
      if (sj && sj->play && sj->joint.valid()) physics_.set_joint_play(sj->joint, on ? physics::World::JointPlay{} : sj->play_def);
    }
    if (on) {
      hold_walker_pose(*w);
      for (i32 j = 0; j < kJoints; ++j) w->pose_hold[j] = clamp(w->pose_hold[j], kDuckLinks[j + 1].lower, kDuckLinks[j + 1].upper);
      w->pose_origin = physics_.pose(w->trunk);
      w->pose_lift = w->pose_pitch = w->pose_lift_to = w->pose_pitch_to = 0;
    }
    w->pose_servo = false;
  }
  return true;
}

bool GameWorld::walker_pose_body(ActorId id, f32& lift, f32& pitch) const {
  for (const auto& w : walkers_)
    if (w->actor == id && w->pose_edit) {
      lift = w->pose_lift_to;
      pitch = w->pose_pitch_to;
      return true;
    }
  return false;
}

bool GameWorld::set_walker_pose_body(ActorId id, f32 lift, f32 pitch) {
  WalkerBrain* w = walker_brain(id);
  if (!w || !w->pose_edit || !std::isfinite(lift) || !std::isfinite(pitch)) return false;
  lift = clamp(lift, kMotionMinLift, kMotionMaxLift);
  pitch = clamp(pitch, -kMotionMaxPitch, kMotionMaxPitch);
  // The hand does not jump: the trunk floats there over the next steps (drive_walkers), and the
  // limbs come along on their joints.
  w->pose_lift_to = lift;
  w->pose_pitch_to = pitch;
  return true;
}

bool GameWorld::set_walker_pose(ActorId id, const f32 joints[14]) {
  WalkerBrain* w = walker_brain(id);
  if (!w || !w->pose_edit) return false;
  for (i32 j = 0; j < kJoints; ++j) {
    if (!std::isfinite(joints[j])) return false;
    w->pose_hold[j] = clamp(kDuckLinks[j + 1].home + joints[j], kDuckLinks[j + 1].lower, kDuckLinks[j + 1].upper);
  }
  w->pose_servo = true;
  return true;
}

bool GameWorld::set_walker_action(ActorId id, const f32 action[14]) {
  WalkerBrain* w = walker_brain(id);
  if (!w) return false;
  for (i32 j = 0; j < kJoints; ++j) w->external_action[j] = std::isfinite(action[j]) ? action[j] : 0.0f;
  return true;
}

bool GameWorld::set_walker_encoder_bias(ActorId id, const f32 bias[14]) {
  WalkerBrain* w = walker_brain(id);
  if (!w) return false;
  for (i32 j = 0; j < kJoints; ++j) w->encoder_bias[j] = std::isfinite(bias[j]) ? bias[j] : 0.0f;
  return true;
}

bool GameWorld::set_walker_targets(ActorId id, const f32* target, f32 gain) {
  WalkerBrain* w = walker_brain(id);
  if (!w) return false;
  if (target) {
    if (!(gain > 0 && gain <= 1)) return false;
    for (i32 j = 0; j < kJoints; ++j)
      if (!std::isfinite(target[j])) return false;
  }
  w->given = target != nullptr;
  w->given_gain = target ? gain : 1;
  if (target) std::memcpy(w->given_target, target, sizeof w->given_target);
  return true;
}

bool GameWorld::walker_body(ActorId id, WalkerBody& out) const {
  const WalkerBrain* w = walker_brain(id);
  if (!w) return false;
  const f32 S = kDuckScale, slow = std::sqrt(S);
  const physics::Pose tp = physics_.pose(w->trunk);
  out.position = tp.position * (1 / S);
  out.rotation = tp.rotation;
  // (the physics' linear velocity is the centre of mass's: the origin's is that less the turn about it)
  const Vec3 spin = physics_.angular_velocity(w->trunk);
  out.velocity = (physics_.linear_velocity(w->trunk) - cross(spin, physics_.center(w->trunk) - tp.position)) * (slow / S);
  out.spin = spin * slow;
  for (i32 j = 0; j < kJoints; ++j) {
    out.joint[j] = physics_.joint_angle(w->joint[j]->joint) - kDuckLinks[j + 1].home;
    out.joint_speed[j] = physics_.joint_speed(w->joint[j]->joint) * slow;
  }
  return true;
}

namespace {
bool whole(Vec3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
/// A body that is all numbers, its attitude a rotation; `trunk`: the attitude at length 1.
bool whole_body(const GameWorld::WalkerBody& body, Quat& trunk) {
  const Quat& q = body.rotation;
  const f32 qq = q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
  bool finite = whole(body.position) && whole(body.velocity) && whole(body.spin) && std::isfinite(qq) && qq > 0.5f && qq < 2.0f;
  for (i32 j = 0; j < kJoints; ++j) finite = finite && std::isfinite(body.joint[j]) && std::isfinite(body.joint_speed[j]);
  if (!finite) return false;
  const f32 norm = 1 / std::sqrt(qq);
  trunk = Quat{q.x * norm, q.y * norm, q.z * norm, q.w * norm};
  return true;
}
}  // namespace

bool GameWorld::walker_support(const WalkerBody& body, WalkerSupport& out, i32 point) {
  Quat trunk;
  if (!whole_body(body, trunk)) return false;
  // The robot's own size and time; the beak closed.
  f32 angle[kLinkCount] = {};
  for (i32 i = 1; i < kLinkCount; ++i) angle[i] = kDuckLinks[i].home + (i <= kJoints ? body.joint[i - 1] : 0.0f);
  Quat turn[kLinkCount];
  Vec3 at[kLinkCount];
  duck_links(angle, turn, at);
  // Every link relative to the trunk's origin: where its joint is, how it turns, how its joint moves.
  Vec3 joint_at[kLinkCount], spin[kLinkCount], joint_velocity[kLinkCount];
  for (i32 i = 0; i < kLinkCount; ++i) joint_at[i] = trunk.rotate(at[i] - at[0]);
  spin[0] = body.spin;
  joint_velocity[0] = {};
  for (i32 i = 1; i < kLinkCount; ++i) {
    const i32 parent = kDuckLinks[i].parent < 0 ? 0 : kDuckLinks[i].parent;
    spin[i] = spin[parent] + (trunk * turn[parent]).rotate(kDuckLinks[i].axis) * (i <= kJoints ? body.joint_speed[i - 1] : 0.0f);
    joint_velocity[i] = joint_velocity[parent] + cross(spin[parent], joint_at[i] - joint_at[parent]);
  }
  bool found = false;
  for (const DuckHullDef& h : kDuckHulls) {
    if (point >= 0 && (point < h.first || point >= h.first + h.count)) continue;
    const Quat q = trunk * turn[h.link];
    for (i32 k = point >= 0 ? point - h.first : 0; k < h.count; ++k) {
      const f32* p = kDuckHullPoints + 3 * (h.first + k);
      const Vec3 arm = q.rotate({p[0], p[1], p[2]});
      const Vec3 r = joint_at[h.link] + arm;
      if (point < 0 && found && !(r.z < out.at.z)) continue;
      out.point = h.first + k;
      out.at = r;
      out.velocity = joint_velocity[h.link] + cross(spin[h.link], arm);
      found = true;
      if (point >= 0) return true;
    }
  }
  return found;
}

bool GameWorld::set_walker_figure(ActorId trunk_id, const WalkerBody& body) {
  Quat trunk;
  if (!whole_body(body, trunk)) return false;
  SimBody* bodies[kLinkCount] = {};
  for (i32 i = 0; i < kLinkCount; ++i) {
    const auto it = body_of_actor_.find(trunk_id + static_cast<ActorId>(i));
    if (it == body_of_actor_.end() || !it->second->body.valid() || it->second->plan.motion != Motion::kinematic) return false;
    bodies[i] = it->second;
  }
  f32 angle[kLinkCount] = {};
  for (i32 i = 1; i < kLinkCount; ++i) angle[i] = kDuckLinks[i].home + (i <= kJoints ? body.joint[i - 1] : 0.0f);
  Quat turn[kLinkCount];
  Vec3 at[kLinkCount];
  duck_links(angle, turn, at);
  for (i32 i = 0; i < kLinkCount; ++i) {
    const physics::Pose p{body.position * kDuckScale + trunk.rotate((at[i] - at[0]) * kDuckScale), trunk * turn[i]};
    physics_.set_pose(bodies[i]->body, p);
    physics_.set_linear_velocity(bodies[i]->body, {});
    physics_.set_angular_velocity(bodies[i]->body, {});
    bodies[i]->prev = p;   // (shown where it is: nothing to blend from)
  }
  return true;
}

bool GameWorld::set_walker_body(ActorId id, const WalkerBody& body) {
  WalkerBrain* w = walker_brain(id);
  if (!w) return false;
  Quat trunk;
  if (!whole_body(body, trunk)) return false;
  const f32 S = kDuckScale, slow = std::sqrt(S);
  // Each link's angle and speed: the 14 as given, the beak's as it is.
  f32 angle[kLinkCount] = {}, speed[kLinkCount] = {};
  for (i32 j = 0; j < kJoints; ++j) {
    angle[j + 1] = kDuckLinks[j + 1].home + body.joint[j];
    speed[j + 1] = body.joint_speed[j] / slow;  // the world's time (it runs `slow` times slower than the robot's)
  }
  angle[kMouthLink] = w->mouth ? physics_.joint_angle(w->mouth->joint) : kDuckLinks[kMouthLink].home;
  speed[kMouthLink] = w->mouth ? physics_.joint_speed(w->mouth->joint) : 0.0f;
  Quat turn[kLinkCount];
  Vec3 at[kLinkCount];
  duck_links(angle, turn, at);
  // Where every link is, then how it moves: a link turns with its parent and about its own hinge, and
  // its joint moves with the parent. A body's linear velocity is its centre of mass's (as the physics
  // has it now: a varied robot's is not the table's).
  const Vec3 origin = body.position * S;
  Vec3 joint_at[kLinkCount], spin[kLinkCount], joint_velocity[kLinkCount];
  for (i32 i = 0; i < kLinkCount; ++i) {
    joint_at[i] = origin + trunk.rotate((at[i] - at[0]) * S);
    if (w->bodies[i].valid()) physics_.set_pose(w->bodies[i], {joint_at[i], trunk * turn[i]});
  }
  spin[0] = body.spin * (1 / slow);
  joint_velocity[0] = body.velocity * (S / slow);
  for (i32 i = 1; i < kLinkCount; ++i) {
    const i32 parent = kDuckLinks[i].parent < 0 ? 0 : kDuckLinks[i].parent;
    spin[i] = spin[parent] + (trunk * turn[parent]).rotate(kDuckLinks[i].axis) * speed[i];
    joint_velocity[i] = joint_velocity[parent] + cross(spin[parent], joint_at[i] - joint_at[parent]);
  }
  for (i32 i = 0; i < kLinkCount; ++i) {
    if (!w->bodies[i].valid()) continue;
    physics_.set_linear_velocity(w->bodies[i], joint_velocity[i] + cross(spin[i], physics_.center(w->bodies[i]) - joint_at[i]));
    physics_.set_angular_velocity(w->bodies[i], spin[i]);
    physics_.set_awake(w->bodies[i], true);
  }
  for (i32 j = 0; j < kJoints; ++j) physics_.restart_joint(w->joint[j]->joint);
  if (w->mouth) physics_.restart_joint(w->mouth->joint);
  // What its controller remembers of the body: the joint speeds of the last tick, the trunk a step ago.
  std::memcpy(w->joint_speed, body.joint_speed, sizeof w->joint_speed);
  w->trunk_seen = false;
  return true;
}

bool GameWorld::walker_tick_due(ActorId id) const {
  const WalkerBrain* w = walker_brain(id);
  return w && w->step % static_cast<u64>(w->decimation) == 0;
}

bool GameWorld::set_walker_feed(ActorId id, const WalkerFeed& feed) {
  WalkerBrain* w = walker_brain(id);
  if (!w) return false;
  w->fed = true;
  w->feed = feed;
  return true;
}

bool GameWorld::clear_walker_feed(ActorId id) {
  WalkerBrain* w = walker_brain(id);
  if (!w) return false;
  w->fed = false;
  return true;
}

bool GameWorld::walker_output(ActorId id, WalkerOutput& out) const {
  const WalkerBrain* w = walker_brain(id);
  if (!w) return false;
  std::memcpy(out.target, w->target, sizeof out.target);
  out.gain = w->joint[0] ? w->joint[0]->motor_state.gain : 0.0f;
  out.mouth = w->mouth ? w->mouth->servo_target : 0.0f;
  out.driving = w->driving;
  out.parked = w->fall.parked && w->fall.phase == WalkerBrain::Fall::Phase::idle;
  out.network = w->fall.phase == WalkerBrain::Fall::Phase::idle && !w->fall.parked && !w->pickup.paused;
  return true;
}

bool GameWorld::walker_last_observation(ActorId id, f32 observation[61]) const {
  const WalkerBrain* w = walker_brain(id);
  if (!w) return false;
  std::memcpy(observation, w->last_obs, sizeof w->last_obs);
  return true;
}

bool GameWorld::walker_observation(ActorId id, f32 obs[61]) const {
  // The same as drive_walkers builds it (keep the two in step): IMU, joints, the joint speeds of the
  // last tick, the last action, then the command slots.
  const WalkerBrain* w = walker_brain(id);
  if (!w) return false;
  const f32 slow = std::sqrt(kDuckScale);
  const physics::Pose tp = physics_.pose(w->trunk);
  const Quat qi{-tp.rotation.x, -tp.rotation.y, -tp.rotation.z, tp.rotation.w};
  const Vec3 gyro = qi.rotate(physics_.angular_velocity(w->trunk)) * slow;
  const Vec3 gravity = qi.rotate({0, 0, -1});
  for (i32 i = 0; i < 61; ++i) obs[i] = 0;
  obs[0] = gyro.x; obs[1] = gyro.y; obs[2] = gyro.z;
  obs[3] = gravity.x; obs[4] = gravity.y; obs[5] = gravity.z;
  for (i32 j = 0; j < kJoints; ++j) {
    obs[6 + j] = encoder_angle(physics_, w->joint[j]->joint, w->script_timing && w->joint[j]->play) - kDuckLinks[j + 1].home;
    obs[20 + j] = w->script_timing ? encoder_speed(physics_, w->joint[j]->joint, w->joint[j]->play) * slow : w->joint_speed[j];
    obs[34 + j] = w->action[j];
  }
  for (int i = 0; i < 3; ++i) obs[48 + i] = w->command[i];
  for (int i = 0; i < 4; ++i) obs[51 + i] = w->head[i];
  obs[57] = w->body[0];
  obs[58] = w->body[1];
  obs[59] = w->body[2];
  return true;
}

bool GameWorld::walker_probe(ActorId id, WalkerProbe& out) const {
  const WalkerBrain* w = walker_brain(id);
  if (!w) return false;
  const f32 S = kDuckScale, slow = std::sqrt(S);
  const physics::Pose tp = physics_.pose(w->trunk);
  out.position = tp.position * (1 / S);
  out.rotation = tp.rotation;
  out.velocity = physics_.linear_velocity(w->trunk) * (slow / S);
  out.spin = physics_.angular_velocity(w->trunk) * slow;
  const Quat qi{-tp.rotation.x, -tp.rotation.y, -tp.rotation.z, tp.rotation.w};
  out.gravity = qi.rotate({0, 0, -1});
  auto own = [&](physics::Body b) {
    for (const physics::Body& o : w->bodies) if (o.valid() && o == b) return true;
    return false;
  };
  std::vector<std::pair<physics::Body, f32>> touch;
  const i32 feet[2] = {5, 14};  // the ankle links carry the soles (left, right)
  out.self_contact = out.body_contact = out.part_contact = false;
  for (i32 i = 0; i < WalkerBrain::kBodies; ++i) {
    if (!w->bodies[i].valid()) continue;
    touch.clear();
    physics_.touching_of(w->bodies[i], static_cast<u64>(kDuckPartBits | kDuckSoleBit), touch);  // (a part or a sole on a part or a sole)
    for (const auto& [other, impulse] : touch)
      if (impulse > 0 && own(other)) out.part_contact = true;
    touch.clear();
    physics_.touching_of(w->bodies[i], ~static_cast<u64>(kDuckPartBits), touch);  // (the parts touch only the robot itself)
    // A touch is a force: Box3D also lists pairs that are only near each other (within its margin,
    // no impulse yet) - a thigh 2 mm above the floor in a crouch does not touch it.
    for (const auto& [other, impulse] : touch) {
      if (!(impulse > 0)) continue;
      if (own(other)) out.self_contact = true;
      else if (i != feet[0] && i != feet[1]) out.body_contact = true;
    }
  }
  for (int f = 0; f < 2; ++f) {
    out.foot_contact[f] = false;
    const physics::Body b = w->bodies[feet[f]];
    if (!b.valid()) continue;
    touch.clear();
    physics_.touching(b, touch);
    for (const auto& [other, impulse] : touch) if (impulse > 0 && !own(other)) out.foot_contact[f] = true;
    out.foot_height[f] = physics_.pose(b).position.z / S;
  }
  if (const DuckSiteDef* tip = site("mouth_tip"); tip && w->bodies[tip->link].valid()) {
    const physics::Pose head = physics_.pose(w->bodies[tip->link]);
    out.beak = (head.position + head.rotation.rotate(tip->pos * S)) * (1 / S);
  }
  for (i32 j = 0; j < kJoints; ++j) {
    out.joint[j] = encoder_angle(physics_, w->joint[j]->joint, w->script_timing && w->joint[j]->play) - kDuckLinks[j + 1].home;
    out.joint_speed[j] = encoder_speed(physics_, w->joint[j]->joint, w->script_timing && w->joint[j]->play) * slow;
    out.play[j] = physics_.joint_play_angle(w->joint[j]->joint);
    out.action[j] = w->action[j];
    if (w->joint[j]->motor) {
      const ServoMotorState& m = w->joint[j]->motor_state;
      out.servo_motor_before[j] = m.motor_before;
      out.servo_load[j] = m.external;
      out.servo_speed[j] = m.speed;
      out.servo_friction[j] = m.friction;
      out.servo_friction_given[j] = physics_.joint_friction_torque(w->joint[j]->joint) / (S * S * S * S);
      out.servo_motor[j] = m.motor;
    }
  }
  return true;
}

f32 micro_duck_standing_height() { return kDuckLinks[0].pos.z; }

// The head's gaze IK: kinematics::head::HeadFk::look_at of pollen-robotics/microduck @ 600d123
// (kinematics/src/head.rs), on Kern's model. The head chain (neck_pitch, head_pitch, head_yaw,
// head_roll) posed by its four angles - here as offsets from home, the convention of the head
// command - everything else at home; the camera is the MJCF site head_camera (its x axis is where
// it looks). Damped Gauss-Newton on head_pitch and head_yaw with a forward-difference Jacobian,
// the neck as given, the roll level, every step clamped to the joints' travel: as the original.
void micro_duck_look_at(const f64 target_in_trunk[3], f64 neck, f64 out[4]) {
  struct V { f64 x, y, z; };
  auto rot = [](V v, V a, f64 t) {  // Rodrigues: v turned by t about unit axis a
    const f64 c = kern::dm::cos(t), s = kern::dm::sin(t), d = a.x * v.x + a.y * v.y + a.z * v.z;
    const V x{a.y * v.z - a.z * v.y, a.z * v.x - a.x * v.z, a.x * v.y - a.y * v.x};
    return V{v.x * c + x.x * s + a.x * d * (1 - c), v.y * c + x.y * s + a.y * d * (1 - c), v.z * c + x.z * s + a.z * d * (1 - c)};
  };
  const DuckSiteDef* cam = nullptr;
  for (const DuckSiteDef& d : kDuckSites) if (std::strcmp(d.name, "head_camera") == 0) cam = &d;
  out[0] = out[1] = out[2] = out[3] = 0;
  if (!cam) return;
  const i32 chain[4] = {6, 7, 8, 9};  // the links behind neck_pitch, head_pitch, head_yaw, head_roll
  auto unit = [](Vec3 a) { const f64 n = std::sqrt(f64(a.x) * a.x + f64(a.y) * a.y + f64(a.z) * a.z); return V{a.x / n, a.y / n, a.z / n}; };
  // The camera's place and axes in the trunk's frame (the home pose's world axes, the trunk's origin).
  auto camera = [&](const f64 q[4], V& pos, V& fwd, V& left, V& up) {
    const Vec3 base = kDuckLinks[cam->link].pos;
    pos = {f64(base.x) + cam->pos.x, f64(base.y) + cam->pos.y, f64(base.z) + cam->pos.z};
    fwd = {cam->x.x, cam->x.y, cam->x.z};
    left = {cam->y.x, cam->y.y, cam->y.z};
    up = {cam->z.x, cam->z.y, cam->z.z};
    for (i32 k = 3; k >= 0; --k) {  // the product of exponentials, the last joint first
      const DuckLinkDef& l = kDuckLinks[chain[k]];
      const V a = unit(l.axis), P{l.pos.x, l.pos.y, l.pos.z};
      const V r = rot({pos.x - P.x, pos.y - P.y, pos.z - P.z}, a, q[k]);
      pos = {P.x + r.x, P.y + r.y, P.z + r.z};
      fwd = rot(fwd, a, q[k]);
      left = rot(left, a, q[k]);
      up = rot(up, a, q[k]);
    }
    const Vec3 o = kDuckLinks[0].pos;
    pos = {pos.x - o.x, pos.y - o.y, pos.z - o.z};
  };
  // The pointing error (sideways, up-down) of a pose, in the camera's axes.
  auto error = [&](const f64 q[4], f64 e[2]) {
    V pos, fwd, left, up;
    camera(q, pos, fwd, left, up);
    const V v{target_in_trunk[0] - pos.x, target_in_trunk[1] - pos.y, target_in_trunk[2] - pos.z};
    const f64 x = v.x * fwd.x + v.y * fwd.y + v.z * fwd.z, y = v.x * left.x + v.y * left.y + v.z * left.z, z = v.x * up.x + v.y * up.y + v.z * up.z;
    e[0] = kern::dm::atan2(-y, x);
    e[1] = kern::dm::atan2(-z, std::sqrt(x * x + y * y));
  };
  auto range = [&](i32 k, f64& lo, f64& hi) {
    const DuckLinkDef& l = kDuckLinks[chain[k]];
    lo = f64(l.lower) - l.home;
    hi = f64(l.upper) - l.home;
  };
  auto clamp_to = [&](i32 k, f64 v) { f64 lo, hi; range(k, lo, hi); return std::clamp(v, lo, hi); };
  constexpr f64 kTolerance = 1e-4, kStepH = 1e-5, kLambda = 1e-3, kMaxStep = 0.7;
  f64 q[4] = {clamp_to(0, neck), 0, 0, 0};
  for (i32 it = 0; it < 30; ++it) {
    f64 e[2];
    error(q, e);
    if (std::max(std::fabs(e[0]), std::fabs(e[1])) < kTolerance) break;
    f64 j[2][2];
    for (i32 col = 0; col < 2; ++col) {
      f64 probe[4] = {q[0], q[1], q[2], q[3]}, ep[2];
      probe[col + 1] += kStepH;
      error(probe, ep);
      j[0][col] = (ep[0] - e[0]) / kStepH;
      j[1][col] = (ep[1] - e[1]) / kStepH;
    }
    const f64 a = j[0][0] * j[0][0] + j[1][0] * j[1][0] + kLambda, b = j[0][0] * j[0][1] + j[1][0] * j[1][1];
    const f64 d = j[0][1] * j[0][1] + j[1][1] * j[1][1] + kLambda;
    const f64 g0 = j[0][0] * e[0] + j[1][0] * e[1], g1 = j[0][1] * e[0] + j[1][1] * e[1];
    const f64 det = a * d - b * b;
    if (std::fabs(det) < 1e-12) break;
    const f64 step0 = (b * g1 - d * g0) / det, step1 = (b * g0 - a * g1) / det;
    const f64 scale = std::min(kMaxStep / kern::dm::hypot(step0, step1), 1.0);
    q[1] = clamp_to(1, q[1] + scale * step0);
    q[2] = clamp_to(2, q[2] + scale * step1);
  }
  for (i32 k = 0; k < 4; ++k) out[k] = q[k];
}

const char* micro_duck_link_name(i32 link) { return link < 0 || link >= kLinkCount ? "" : kDuckLinks[link].body; }

MicroDuckJoint micro_duck_joint(i32 joint) {
  if (joint < 0 || joint > kJoints) return {};   // (kJoints: the beak, behind the 14 of the policies)
  const DuckLinkDef& l = kDuckLinks[joint + 1];
  return {l.lower, l.upper, l.home};
}

bool GameWorld::walker_ground_forces(ActorId id, WalkerGroundForces& out) const {
  const WalkerBrain* w = walker_brain(id);
  if (!w || !w->trunk.valid()) return false;
  out = WalkerGroundForces{};
  std::vector<physics::Body> own;
  for (const physics::Body& b : w->bodies) if (b.valid()) own.push_back(b);
  const Span<const physics::Body> ignore(own.data(), own.size());
  const f32 newton = 1 / (kDuckScale * kDuckScale * kDuckScale);  // a world newton is S^3 real ones
  for (i32 i = 0; i < kLinkCount; ++i) {
    const physics::Body b = w->bodies[static_cast<std::size_t>(i)];
    if (!b.valid()) continue;
    out.housings = out.housings + physics_.contact_force_of(b, kDuckHousingBit, ignore) * newton;
    const char* body = kDuckLinks[i].body;
    const bool head = i == kMouthLink || std::strcmp(body, "neck") == 0 || std::strcmp(body, "neck_pitch") == 0 ||
                      std::strcmp(body, "yaw_roll_motion") == 0 || std::strcmp(body, "jaw_soft") == 0 || std::strcmp(body, "bearing_roll") == 0;
    if (head) out.head = out.head + physics_.contact_force(b, ignore) * newton;
    if (i == 0) out.trunk = physics_.contact_force(b, ignore) * newton;
  }
  return true;
}

bool GameWorld::walker_motion(ActorId id, WalkerMotion& out) const {
  const WalkerBrain* w = walker_brain(id);
  if (!w || !w->trunk.valid()) return false;
  const f32 S = kDuckScale, slow = std::sqrt(S);
  out = WalkerMotion{};
  // A body's centre of mass (world) and the velocity of one of its points (Box3D's linear velocity
  // is its centre of mass's).
  auto centre = [&](physics::Body b) {
    f32 m = 0, I[6];
    Vec3 c;
    physics_.mass_data(b, m, c, I);
    const physics::Pose p = physics_.pose(b);
    return p.position + p.rotation.rotate(c);
  };
  auto point_velocity = [&](physics::Body b, Vec3 point) {
    return physics_.linear_velocity(b) + cross(physics_.angular_velocity(b), point - centre(b));
  };
  const physics::Pose tp = physics_.pose(w->trunk);
  const Quat qi{-tp.rotation.x, -tp.rotation.y, -tp.rotation.z, tp.rotation.w};
  out.root_velocity = qi.rotate(point_velocity(w->trunk, tp.position)) * (slow / S);
  out.root_spin = qi.rotate(physics_.angular_velocity(w->trunk)) * slow;
  std::vector<physics::Body> own;
  for (const physics::Body& b : w->bodies) if (b.valid()) own.push_back(b);
  std::vector<std::pair<physics::Body, f32>> touch;
  const char* names[2] = {"left_foot", "right_foot"};
  for (int f = 0; f < 2; ++f) {
    const DuckSiteDef* site_def = site(names[f]);
    if (!site_def || !w->bodies[site_def->link].valid()) continue;
    const physics::Body b = w->bodies[site_def->link];
    const physics::Pose lp = physics_.pose(b);
    const Vec3 at = lp.position + lp.rotation.rotate(site_def->pos * S);
    out.foot_position[f] = at * (1 / S);
    out.foot_velocity[f] = point_velocity(b, at) * (slow / S);
    // The foot_height_scan on a flat floor: every ray of its ring goes straight down to the floor
    // (z = 0); a site below the floor's surface reads 0.
    out.foot_clearance[f] = max_of(0.0f, at.z / S);
    touch.clear();
    physics_.touching(b, touch);
    for (const auto& [other, impulse] : touch) {
      bool mine = false;
      for (const physics::Body& o : own) mine = mine || o == other;
      if (impulse > 0 && !mine) out.foot_contact[f] = true;
    }
    // A world newton is S^3 real ones (mass S^3, length S, time sqrt(S)).
    out.foot_force[f] = physics_.contact_force(b, Span<const physics::Body>(own.data(), own.size())) * (1 / (S * S * S));
  }
  // Pairs of its own links in contact, by any of their colliders - soles and printed parts (each counted
  // once: the lower index lists it).
  for (std::size_t i = 0; i < own.size(); ++i) {
    touch.clear();
    physics_.touching_of(own[i], ~0ull, touch);
    for (const auto& [other, impulse] : touch) {
      if (!(impulse > 0)) continue;
      for (std::size_t j = i + 1; j < own.size(); ++j)
        if (own[j] == other) { ++out.self_contacts; break; }
    }
  }
  // The whole robot's angular momentum about its centre of mass (MuJoCo's subtreeangmom).
  f32 mass = 0;
  Vec3 com, momentum;
  struct Part { f32 m; Vec3 c, v, w; f32 I[6]; Quat q; };
  std::vector<Part> parts;
  for (const physics::Body& b : own) {
    Part p;
    Vec3 local;
    physics_.mass_data(b, p.m, local, p.I);
    const physics::Pose pose = physics_.pose(b);
    p.c = pose.position + pose.rotation.rotate(local);
    p.v = physics_.linear_velocity(b);
    p.w = physics_.angular_velocity(b);
    p.q = pose.rotation;
    mass += p.m;
    com = com + p.c * p.m;
    momentum = momentum + p.v * p.m;
    parts.push_back(p);
  }
  if (mass > 0) {
    com = com * (1 / mass);
    const Vec3 v_com = momentum * (1 / mass);
    Vec3 L;
    for (const Part& p : parts) {
      L = L + cross(p.c - com, p.v - v_com) * p.m;
      // R I R^T w: the body's spin in its own frame, through its inertia, back to the world.
      const Quat qi_body{-p.q.x, -p.q.y, -p.q.z, p.q.w};
      const Vec3 wl = qi_body.rotate(p.w);
      const Vec3 Iw{p.I[0] * wl.x + p.I[3] * wl.y + p.I[4] * wl.z,
                    p.I[3] * wl.x + p.I[1] * wl.y + p.I[5] * wl.z,
                    p.I[4] * wl.x + p.I[5] * wl.y + p.I[2] * wl.z};
      L = L + p.q.rotate(Iw);
    }
    out.angular_momentum = L * (slow / (S * S * S * S * S));
  }
  return true;
}

bool GameWorld::walker_push(ActorId id, Vec3 velocity) {
  WalkerBrain* w = walker_brain(id);
  if (!w) return false;
  const Vec3 dv = velocity * (kDuckScale / std::sqrt(kDuckScale));  // real m/s -> world m/s
  for (const physics::Body& b : w->bodies)
    if (b.valid()) physics_.set_linear_velocity(b, physics_.linear_velocity(b) + dv);
  return true;
}

GameWorld::WalkerBrain* GameWorld::walker_brain(ActorId id) const {
  for (const auto& w : walkers_)
    if (!id || w->actor == id) return w.get();
  return nullptr;
}

std::vector<ActorId> GameWorld::walkers() const {
  std::vector<ActorId> out;
  for (const auto& w : walkers_) out.push_back(w->actor);
  return out;
}

bool GameWorld::walker_sensors(ActorId id, WalkerSensors& out) const {
  const WalkerBrain* w = walker_brain(id);
  if (!w) return false;
  out = w->sensors;
  return true;
}

bool GameWorld::walker_camera(ActorId id, Camera& out) const {
  const WalkerBrain* w = walker_brain(id);
  const DuckSiteDef* cam = site("head_camera");
  if (!w || !cam || !w->joint[8]) return false;
  const physics::Pose head = physics_.pose(w->joint[8]->b);
  out = Camera{};
  out.eye = head.position + head.rotation.rotate(cam->pos * kDuckScale);
  out.target = out.eye + head.rotation.rotate(cam->x);
  out.up = head.rotation.rotate(cam->z);
  out.fov = kCameraLong;  // vertical: the frame's long axis stands upright (see kCameraAspect)
  out.near = 0.01f * kDuckScale;
  out.far = 400;
  return true;
}

bool GameWorld::walker_command(ActorId id, f32 forward, f32 strafe, f32 turn, f32 hold) {
  bool any = false;
  for (auto& w : walkers_)
    if (!id || w->actor == id) {
      w->drive_cmd[0] = forward;
      w->drive_cmd[1] = strafe;
      w->drive_cmd[2] = turn;
      w->drive_left = hold > 0 ? hold : -1;
      any = true;
    }
  return any;
}

bool GameWorld::walker_look(ActorId id, f32 yaw, f32 pitch, f32 hold, f32 neck) {
  bool any = false;
  for (auto& w : walkers_)
    if (!id || w->actor == id) {
      w->look_cmd[0] = yaw;
      w->look_cmd[1] = pitch;
      w->look_neck = neck;
      w->look_left = hold > 0 ? hold : -1;
      any = true;
    }
  return any;
}

bool GameWorld::walker_set_autonomous(ActorId id, bool on) {
  bool any = false;
  for (auto& w : walkers_)
    if (!id || w->actor == id) {
      w->autonomous = on;
      if (on) w->drive_left = w->look_left = 0;  // hand back to the brain
      any = true;
    }
  return any;
}

bool GameWorld::walker_soccer(ActorId id, bool on) {
  bool any = false;
  for (auto& w : walkers_)
    if (!id || w->actor == id) {
      w->soccer_external = on;
      any = true;
    }
  return any;
}

bool GameWorld::walker_quack(ActorId id) {
  bool any = false;
  for (auto& w : walkers_)
    if (!id || w->actor == id) {
      walker_say(*w, "chirp");
      w->beak_open = .25f;  // the beak opens with the call (robotd: the chirp trigger opens the mouth)
      any = true;
    }
  return any;
}

/// One call of the duck's voice (robotd/src/sound.rs): a random variant of the tag in this duck's
/// own voice; a new call cuts the one it was making; while the wheee ride has the speaker, one-shots
/// are dropped.
void GameWorld::walker_say(WalkerBrain& w, const char* tag) {
  if (w.wheee != WalkerBrain::Wheee::off) return;
  const u32 n = audio::duck_variant_count(tag);
  w.voice_rng ^= w.voice_rng << 13;
  w.voice_rng ^= w.voice_rng >> 17;
  w.voice_rng ^= w.voice_rng << 5;
  const u32 variant = n ? w.voice_rng % n : 0;
  voice_cue(w, std::string("builtin:duck_") + tag + "_" + std::to_string(w.voice_seed) + "_" + std::to_string(variant));
  w.said = tag;
}

void GameWorld::warm_walker_voices() {
  // The duck's calls are synthesised on first use otherwise - tens of milliseconds each on a phone,
  // long enough to starve the audio output (a click) and stall the frame. Most used first.
  static constexpr const char* kTags[] = {"chirp", "greet", "inquire", "peck", "coo", "alarm", "wheee"};
  for (auto& w : walkers_) {
    for (;;) {
      u32 index = w->warm_index, tag = 0;
      while (tag < std::size(kTags) && index >= audio::duck_variant_count(kTags[tag])) index -= audio::duck_variant_count(kTags[tag++]);
      if (tag >= std::size(kTags)) break;  // this duck's voice is complete
      ++w->warm_index;
      if (audio::duck_voice_warm(kTags[tag], w->voice_seed, index)) return;  // one synthesis per frame
    }
  }
}

void GameWorld::voice_cue(WalkerBrain& w, const std::string& sound, bool silence) {
  SoundCue c;
  c.sound = sound;
  c.position = physics_.pose(w.joint[8] ? w.joint[8]->b : w.trunk).position;  // the speaker is in the head
  c.volume = 1;
  c.spatial = true;
  c.bus = audio::Bus::voice;
  c.actor = w.actor;
  c.voice = !silence;
  c.silence = silence;
  if (cues_.size() >= 64) cues_.erase(cues_.begin());
  cues_.push_back(std::move(c));
}

/// The wheee ride (sound.rs Ride): start, the loop for as long as it is held, then the end.
void GameWorld::walker_wheee(WalkerBrain& w, bool held) {
  using Wheee = WalkerBrain::Wheee;
  const std::string base = "_" + std::to_string(w.voice_seed) + "_" + std::to_string(w.wheee_variant);
  if (held && w.wheee == Wheee::off) {
    w.voice_rng ^= w.voice_rng << 13;
    w.voice_rng ^= w.voice_rng >> 17;
    w.voice_rng ^= w.voice_rng << 5;
    w.wheee_variant = w.voice_rng % max_of(1u, audio::duck_variant_count("wheee"));
    std::vector<f32> start, loop, end;
    audio::render_duck_wheee(w.voice_seed, w.wheee_variant, 8000, start, loop, end);  // only its length
    w.wheee_left = static_cast<f32>(start.size()) / 8000.0f;
    w.wheee = Wheee::start;
    voice_cue(w, "builtin:duck_wheee-start_" + std::to_string(w.voice_seed) + "_" + std::to_string(w.wheee_variant));
    w.said = "wheee";
  } else if (w.wheee == Wheee::start) {
    w.wheee_left -= kControlPeriod;
    if (w.wheee_left <= 0) {
      if (held) { w.wheee = Wheee::loop; voice_cue(w, "builtin:duck_wheee-loop" + base); }
      else { w.wheee = Wheee::off; voice_cue(w, "builtin:duck_wheee-end" + base); }
    }
  } else if (w.wheee == Wheee::loop && !held) {
    w.wheee = Wheee::off;
    voice_cue(w, "builtin:duck_wheee-end" + base);
  }
}

bool GameWorld::walker_sees(ActorId id, ActorId target, bool& visible, f32& bearing, f32& distance) const {
  visible = false;
  bearing = 0;
  distance = -1;
  const WalkerBrain* w = walker_brain(id);
  Camera cam;
  Mat4 m;
  if (!w || !target || !walker_camera(w->actor, cam) || !actor_matrix(target, m)) return false;
  // The target's centre in the camera's frame: inside the picture (37.4 wide x 62 high) and not hidden.
  const Vec3 to = m.translation() - cam.eye, f = normalize(cam.target - cam.eye), u = normalize(cam.up), r = cross(f, u);
  const f32 x = dot(to, f), y = dot(to, r), z = dot(to, u);
  distance = length(to);
  bearing = kern::dm::atan2(-y, x);
  if (x <= 0) return true;
  const f32 tan_v = kern::dm::tan(cam.fov / 2), tan_h = tan_v * kCameraAspect;
  if (std::fabs(y) > x * tan_h || std::fabs(z) > x * tan_v) return true;
  const physics::RayHit hit = physics_.cast_ray_ignoring(cam.eye, to, Span<const physics::Body>(w->bodies, WalkerBrain::kBodies));
  auto it = actor_of_body_.find(hit.body.id);
  // Seen when the first thing on the line is the target itself (or one of its welded parts).
  visible = !hit.hit || (it != actor_of_body_.end() && (it->second == target || level_.body_owner(target) == it->second));
  return true;
}

bool GameWorld::walker_servo_load(ActorId id, f32& strain, f32& drive, f32& speed) const {
  const WalkerBrain* w = walker_brain(id);
  strain = drive = speed = 0;
  if (!w) return false;
  strain = w->servo_strain;
  drive = w->servo_drive;
  speed = w->servo_speed;
  return true;
}

GameWorld::PolicyStatus GameWorld::walker_abilities(const WalkerBrain& w) const {
  const PolicySet& set = policy_set();
  PolicyStatus out;
  out.ground_pick = !w.rollers && walker_policy(set.pick.file) != nullptr;
  out.sit_stand = !w.rollers && walker_policy(set.sitstand) != nullptr;
  const i32 kick = skill_index("kick_left");
  out.kick_left = !w.rollers && kick >= 0 && walker_policy(set.skills[static_cast<std::size_t>(kick)].file) != nullptr;
  return out;
}

bool GameWorld::walker_pet(ActorId id, f32 seconds) {
  WalkerBrain* w = walker_brain(id);
  if (!w) return false;
  w->petted_until = seconds > 0 ? sim_time_ + seconds * std::sqrt(kDuckScale) : -1;
  return true;
}

bool GameWorld::walker_hear(ActorId id, bool voice) {
  WalkerBrain* w = walker_brain(id);
  if (!w) return false;
  w->heard = voice ? 2 : 1;
  return true;
}

bool GameWorld::walker_holding(ActorId id) const {
  // The mouth servo's own encoder: told to shut, it stops short of its pads - something is in the beak.
  const WalkerBrain* w = walker_brain(id);
  if (!w || !w->mouth || w->rollers) return false;
  const bool shutting = w->mouth->servo_target <= mouth_target(0) + 1e-4f;
  return shutting && physics_.joint_angle(w->mouth->joint) > kHoldingAngle;
}

std::string GameWorld::walker_state(ActorId id) const {
  const WalkerBrain* w = walker_brain(id);
  if (!w) return {};
  if (w->pickup.paused) return "Held";  // robotd: picked up, the policy paused
  if (w->manual_left > 0) return "Driven";
  if (w->drive_left != 0) return "Logic";
  return w->autonomous ? w->state : "Idle";
}

/// One frame of the head ToF: 64 beams from the sensor (Box3D ray casts that skip the robot's own
/// links), classified like the robot does it (kinematics/src/tof.rs): floor, too close, obstacle.
void GameWorld::sense_walker(WalkerBrain& w) {
  const f32 S = kDuckScale;
  WalkerSensors& out = w.sensors;
  const physics::Pose tp = physics_.pose(w.trunk);
  const Quat att = w.fed ? w.feed.attitude : tp.rotation;   // the real robot's, when it is fed
  const Quat qi{-att.x, -att.y, -att.z, att.w};
  out.gravity = qi.rotate({0, 0, -1});
  // The daemon's fall verdict (robotd-params fall_gravity_z, fall_debounce_ms): projected gravity
  // z above -0.5 for 200 ms. sense_walker runs once per control tick.
  w.tilted_for = out.gravity.z > kFallGravityZ ? w.tilted_for + kControlPeriod : 0.0f;
  out.fallen = w.tilted_for >= kFallDebounce;
  const Vec3 v = w.fed ? Vec3{0, 0, 0} : physics_.linear_velocity(w.trunk);   // (the real robot has no velocity sensor)
  out.speed = kern::dm::hypot(v.x, v.y);
  if (sim_time_ + 1e-6 < w.next_tof) return;
  w.next_tof = sim_time_ + 1.0 / (kTofRate / std::sqrt(S));  // 15 Hz real
  out.tof_time = sim_time_;
  const DuckSiteDef* tof = site("tof");
  if (!tof || !w.joint[8]) return;
  const physics::Pose head = physics_.pose(w.joint[8]->b);
  const Vec3 origin = head.position + head.rotation.rotate(tof->pos * S);
  const Vec3 ax = head.rotation.rotate(tof->x), ay = head.rotation.rotate(tof->y), az = head.rotation.rotate(tof->z);
  // The floor under the robot: the lower of its two soles.
  f32 ground = 1e9f;
  for (const DuckHullDef& h : kDuckHulls) {
    if (h.kind != kDuckSole || !w.joint[h.link - 1]) continue;
    const physics::Pose fp = physics_.pose(w.joint[h.link - 1]->b);
    for (i32 k = 0; k < h.count; ++k) {
      const f32* p = kDuckHullPoints + 3 * (h.first + k);
      ground = min_of(ground, (fp.position + fp.rotation.rotate(Vec3{p[0], p[1], p[2]} * S)).z);
    }
  }
  const f32 above_floor = origin.z - ground;
  const f32 half = kTofFov / 2 - kTofFov / kTofSide / 2, step = 2 * half / (kTofSide - 1);
  const Vec3 fwd = tp.rotation.rotate({1, 0, 0});
  const f32 heading = kern::dm::atan2(fwd.y, fwd.x);
  out.nearest = -1;
  out.hits = 0;
  out.forward_observed = 0;
  int blocked_left = 0, blocked_right = 0;
  for (int i = 0; i < WalkerSensors::kZones; ++i) {
    const f32 elevation = half - static_cast<f32>(i / kTofSide) * step, azimuth = half - static_cast<f32>(i % kTofSide) * step;
    const Vec3 beam{kern::dm::cos(elevation) * kern::dm::cos(azimuth), kern::dm::cos(elevation) * kern::dm::sin(azimuth), kern::dm::sin(elevation)};
    const Vec3 dir = ax * beam.x + ay * beam.y + az * beam.z;
    const physics::RayHit hit = physics_.cast_ray_ignoring(origin, dir * (kTofMaxRange * S), Span<const physics::Body>(w.bodies, WalkerBrain::kBodies));
    // A beam within 0.3 rad of the trunk's heading observes the walking path (obstacle.rs: a range,
    // the floor, or "nothing there" all say something).
    if (std::fabs(rt::wrap180((kern::dm::atan2(dir.y, dir.x) - heading) / rt::kDegree) * rt::kDegree) < 0.3f && dir.x * fwd.x + dir.y * fwd.y > 0) ++out.forward_observed;
    if (!hit.hit) { out.range[i] = -1; out.zone[i] = 0; continue; }
    const f32 r = hit.fraction * kTofMaxRange * S;
    out.range[i] = r;
    {  // obstacle.rs: returns above the floor, at most 0.35 m high and 1.5 m away (real)
      const Vec3 p = origin + dir * r;
      const f32 height = p.z - ground, flat = r * kern::dm::hypot(dir.x, dir.y);
      const bool floor = above_floor > 0 && -dir.z > 0 && r * -dir.z >= above_floor * kTofFloorSafety;
      if (!floor && height <= 0.35f * S && flat <= 1.5f * S && out.hits < WalkerSensors::kZones) out.hit[out.hits++] = {p.x, p.y, height};
    }
    const f32 downward = -dir.z;
    if (above_floor > 0 && downward > 0 && r * downward >= above_floor * kTofFloorSafety) { out.zone[i] = 2; continue; }
    const f32 horizontal = r * kern::dm::hypot(dir.x, dir.y);
    if (horizontal < kTofMinRange * S) { out.zone[i] = 1; continue; }
    out.zone[i] = 3;
    if (out.nearest < 0 || horizontal < out.nearest) {
      out.nearest = horizontal;
      out.nearest_bearing = rt::wrap180((kern::dm::atan2(dir.y, dir.x) - heading) / rt::kDegree) * rt::kDegree;
    }
    if (horizontal < 1.0f * S) ((i % kTofSide) < kTofSide / 2 ? blocked_left : blocked_right)++;
  }
  out.free_left = 1 - static_cast<f32>(blocked_left) / (WalkerSensors::kZones / 2);
  out.free_right = 1 - static_cast<f32>(blocked_right) / (WalkerSensors::kZones / 2);
}

void GameWorld::drive_walker(const PlayInput& in, f32 dt) {
  (void)dt;
  // The player's input reaches the walker's controller (drive_walkers runs every walker).
  for (auto& w : walkers_)
    if (w->actor == pw_->actor) { w->input = in; w->has_input = true; }
  pw_->jump_latch = in.jump;  // the duck's voice is in drive_walkers (Space / QUACK: the chirp)
  if (auto it = body_of_actor_.find(pw_->actor); it != body_of_actor_.end()) {
    const Vec3 v = physics_.linear_velocity(it->second->body);
    hud_.speed = kern::dm::hypot(v.x, v.y);
  }
}

/// robotd's Controller::step after the observation is built: expire the windows, pick the network
/// and re-encode the command for it, infer, scale, low-pass (control.rs, in that order).
void GameWorld::run_controller(WalkerBrain& w, f32 obs[61]) {
  using Sit = WalkerBrain::Sit;
  const PolicySet& set = policy_set();
  // Windows first: a tick after a deadline runs the next thing.
  if (w.skill >= 0 && w.skill_remaining <= 0) {
    const SkillDef& d = walker_move(w.skill);
    if (!w.skill_unwinding && d.unwind_s > 0) {
      w.skill_unwinding = true;
      w.skill_remaining = d.unwind_s;
    } else if (!w.skill_unwinding && d.chain && w.skill_chain > 0) {
      w.skill_remaining = d.duration;  // the button still held: another one
      w.skill_chain = 0;
    } else {
      w.skill = -1;
    }
  }
  if (w.sit == Sit::rising && w.sit_remaining <= 0) w.sit = Sit::up;
  // The command each network is trained on, and which network drives.
  std::shared_ptr<const WalkerPolicy> net;
  f32 scale = w.rollers ? kActionScaleRoller : w.robot_actions ? kRobotActionScaleWalk : kActionScaleWalk;
  const f32 twist = std::sqrt(obs[48] * obs[48] + obs[49] * obs[49] + obs[50] * obs[50]);
  if (w.skill >= 0) {
    const SkillDef& d = walker_move(w.skill);
    const f32* c = w.skill_unwinding ? d.unwind : d.command;
    for (int i = 0; i < 3; ++i) obs[48 + i] = c[i];
    for (int i = 51; i < 61; ++i) obs[i] = 0;  // head and body zero-padded, as trained
    if (d.phase_slot >= 0 && d.period > 0) {  // a phase-encoded move (Kern's jump): its clock, as trained
      const f32 a = 2 * 3.14159265f * (d.duration - w.skill_remaining) / d.period;
      obs[d.phase_slot] = kern::dm::cos(a);
      obs[d.phase_slot + 1] = kern::dm::sin(a);
    }
    net = d.net ? d.net : walker_policy(d.file);
    if (d.action_scale >= 0) scale = d.action_scale;
    w.driving = w.skill_unwinding ? d.name + ":unwind" : d.name;
  } else if (w.pick_phase >= 0) {
    const PhaseDef& d = w.rollers ? set.crouch : set.pick;
    const f32 a = 2 * 3.14159265f * w.pick_phase;
    obs[48] = kern::dm::cos(a);
    obs[49] = kern::dm::sin(a);
    obs[50] = 0;
    for (int i = 51; i < 61; ++i) obs[i] = 0;
    net = walker_policy(d.file);
    scale = d.action_scale;
    w.driving = w.rollers ? "crouch" : "ground_pick";
  } else if (w.sit != Sit::up) {
    // The posture flag rides the twist vx slot: 1 sit, 0 stand; head and body stay live.
    obs[48] = w.sit == Sit::sitting ? 1.0f : 0.0f;
    obs[49] = obs[50] = 0;
    net = walker_policy(set.sitstand);
    scale = 1.0f;  // the sit/rise cycle runs at scale 1
    w.driving = w.sit == Sit::sitting ? "sit" : "rise";
  } else if (w.rollers) {
    net = walker_policy("roller.onnx");  // (its observation as walking's: robotd builds one layout, obs.rs)
    w.driving = "walk";
  } else if (w.gait) {
    net = w.gait;  // the Lehrer's network, tried on the duck: it walks, turns and stands as trained
    w.driving = "walk";
  } else if (w.alpha_gait && twist <= kStandingThreshold && w.network("alpha_stand.onnx")) {
    net = w.network("alpha_stand.onnx");
    scale = kStandingActionScale;
    w.driving = "stand";
  } else {
    net = w.network(w.alpha_gait ? "alpha_walking.onnx" : "velstand.onnx");
    w.driving = "walk";
  }
  w.net_file = net ? net->file : std::string();
  // (a network of Kern's Lehrer on the robot - the one that walks, the one that stands and gets up, a move of its own -:
  // as trained, see kRobotActionScaleWalk)
  const bool as_trained = w.robot_actions && net && !net->meta("lehrer").empty();
  if (as_trained) scale = kActionScaleWalk;
  if (w.external && w.skill < 0 && w.pick_phase < 0 && w.sit == Sit::up) {
    std::memcpy(w.action, w.external_action, sizeof w.action);  // training: the learner drives, as trained
    scale = kActionScaleWalk;
    w.driving = "learner";
  } else if (!net) {
    // Its network is not loaded (the page fetches the set, and fetches again after a failure): no
    // other network stands in for it - the servos hold the home pose, and the duck says why once.
    const std::string file = w.rollers ? "roller.onnx" : w.alpha_gait ? "alpha_walking.onnx" : "velstand.onnx";
    if (w.driving != "waiting") say("Micro Duck: " + file + " is not loaded yet, it stands until it is");
    std::fill(std::begin(w.action), std::end(w.action), 0.0f);
    w.driving = "waiting";
  } else {
    net->run(obs, w.action);
  }
  for (i32 j = 0; j < kJoints; ++j) {
    const f32 a = std::isfinite(w.action[j]) ? w.action[j] : 0.0f;
    w.action[j] = a;  // raw: the observation feeds the policy its own output back
    // The servo's goal stays inside the XL330's travel (robotd safety.rs: one turn, centred), not the
    // joint's range: training leaves the target free (MJCF ctrlrange +-10), a goal past the range
    // presses the joint into its stop - the MJCF range, solved as MuJoCo solves a joint limit
    // (JointComponent::limit_softness).
    f32 t = clamp(kDuckLinks[j + 1].home + scale * a, -kActuatorTravel, kActuatorTravel);
    if (w.has_previous) {
      const bool filtered = w.robot_actions && !as_trained;
      const f32 alpha = j >= 5 && j < 9 ? (filtered ? kRobotHeadLowpass : kHeadLowpass) : (filtered ? kRobotLegsLowpass : kLegsLowpass);
      t = alpha * t + (1 - alpha) * w.previous_target[j];
    }
    w.previous_target[j] = t;                  // (what was asked for: the low-pass goes on from there)
    w.target[j] = t - w.encoder_bias[j];       // (where the servo goes for it)
  }
  w.has_previous = true;
  // Advance the windows after the tick that used them.
  if (w.pick_phase >= 0) {
    const PhaseDef& d = w.rollers ? set.crouch : set.pick;
    const f32 before = w.pick_phase;
    w.pick_phase += kControlPeriod / d.period;
    // (With the play network the beak is the network's: it learned when to open and bite.)
    const bool beak = w.kern_extras && !w.rollers && !walker_play_available(w);
    if (beak && before < kPickOpen && w.pick_phase >= kPickOpen) w.mouth_open = 1;  // open at the bottom
    if (beak && before < kPickClose && w.pick_phase >= kPickClose) w.mouth_open = 0;  // bite
    if (w.pick_phase >= d.end_phase) w.pick_phase = -1;
  }
  if (w.skill >= 0) {
    w.skill_remaining -= kControlPeriod;
    w.skill_chain = max_of(0.0f, w.skill_chain - kControlPeriod);
  }
  if (w.sit == Sit::rising) w.sit_remaining -= kControlPeriod;
  w.sit_settle = max_of(0.0f, w.sit_settle - kControlPeriod);
}

void GameWorld::drive_walkers(f32 h) {
  const f32 slow = std::sqrt(kDuckScale);  // simulated time runs this much slower than real time
  for (auto& wp : walkers_) {
    WalkerBrain& w = *wp;
    if (w.pose_edit) {
      // No inference, delayed servo targets or autoplay while posing. Only the
      // Box3D MouseGrab and the deliberately held joint angles drive the model.
      if (w.pose_lift != w.pose_lift_to || w.pose_pitch != w.pose_pitch_to || w.pose_moving) {
        // The hand under the robot (set_walker_pose_body): the whole robot moves as one piece - every
        // link gets the speed of a rigid body around the trunk for this step (1.5 mm and 0.6 degrees
        // at most), so that no joint sees its two links move against each other.
        const f32 dz = clamp(w.pose_lift_to - w.pose_lift, -0.0015f, 0.0015f), da = clamp(w.pose_pitch_to - w.pose_pitch, -0.01f, 0.01f);
        w.pose_lift += dz;
        w.pose_pitch += da;
        w.pose_moving = dz != 0 || da != 0;
        const Vec3 v{0, 0, dz * kDuckScale / h};
        const Vec3 spin = w.pose_origin.rotation.rotate({0, 1, 0}) * (da / h);
        const Vec3 centre = physics_.pose(w.trunk).position;
        for (i32 i = 0; i < WalkerBrain::kBodies; ++i) {
          if (!w.bodies[i].valid()) continue;
          physics_.set_linear_velocity(w.bodies[i], v + cross(spin, physics_.pose(w.bodies[i]).position - centre));
          physics_.set_angular_velocity(w.bodies[i], spin);
        }
      }
      ++w.step;
      continue;
    }
    {
      // (the real robot's attitude and gyro when it is fed: set_walker_feed; the spin in the world frame, sim time)
      const Quat now = w.fed ? w.feed.attitude : physics_.pose(w.trunk).rotation;
      const Vec3 spin = w.fed ? w.feed.attitude.rotate(w.feed.gyro) * (1.0f / slow) : physics_.angular_velocity(w.trunk);
      w.trunk_before = w.trunk_seen ? w.trunk_now : now;
      w.spin_before = w.trunk_seen ? w.spin_now : spin;
      w.trunk_now = now;
      w.spin_now = spin;
      w.trunk_seen = true;
    }
    if (w.given) {
      // The servos' goals as given (set_walker_targets): no observation, no network, no daemon.
      if (w.step % w.decimation == 0) {
        std::memcpy(w.target, w.given_target, sizeof w.target);
        std::memcpy(w.previous_target, w.given_target, sizeof w.previous_target);
        w.has_previous = true;
        w.driving = "given";
        for (i32 j = 0; j < kJoints; ++j) {
          w.joint_speed[j] = encoder_speed(physics_, w.joint[j]->joint, false) * slow;
          const f32 kp = w.joint[j]->motor ? w.joint[j]->motor->kp : kPolicyGain;
          w.joint[j]->motor_state.gain = w.given_gain < 1 ? kp * w.given_gain : 0.0f;  // (0: the model's own P)
        }
      }
    } else if (w.step % w.decimation == 0) {
      // ---- one control tick (50 Hz real): observation -> policy -> joint targets ----------------
      // Who drives: the player's stick, then a Logic command, then the autonomous brain.
      const PlayInput in = w.has_input ? w.input : PlayInput{};
      const bool touched = std::fabs(in.move_x) > 0.05f || std::fabs(in.move_y) > 0.05f;
      if (touched) w.manual_left = 2.0f;  // like the real duck's pad: autonomy pauses while you drive
      // The voice, as robotd plays it: greet when it comes alive and when the pad comes back,
      // inquire when the pad goes, the chirp on a fresh press (the beak open while it is held),
      // the wheee ride while held, a peck as it sits down. Nothing while it idles, walks or looks.
      if (!w.greeted) { w.greeted = true; walker_say(w, "greet"); }
      if (w.has_input && in.gamepad != w.pad_was) {
        walker_say(w, in.gamepad ? "greet" : "inquire");
        w.pad_was = in.gamepad;
      }
      {
        const bool chirp = (in.robot & 64) || in.jump;
        if (chirp && !w.chirp_held) walker_say(w, "chirp");
        w.chirp_held = chirp;
        walker_wheee(w, (in.robot & 128) != 0 || (w.autonomous && w.manual_left <= 0 && w.drive_left == 0 && w.auto_wheee));
        w.beak_trigger = chirp || (in.robot & 128) ? 1.0f : 0.0f;
      }
      // (the Lehrer's walking network on its stage: the network alone - no moves of Pollen's on the keys)
      if (!w.gait && (w.has_input || in.robot)) {
        // (on skates sit and the held roll stay unbound: pad-map mapper.rs Config::ROLLER_UNBOUND, A and X)
        const u32 bound = w.rollers ? ~(1u | 16u) : ~0u;
        const u32 pressed = in.robot & ~w.robot_held & bound;
        if ((pressed & 1) && walker_skill(w.actor, "sit").empty() && w.sit == WalkerBrain::Sit::sitting) walker_say(w, "peck");
        if (pressed & 2) walker_skill(w.actor, "pick");
        if (pressed & 4) walker_skill(w.actor, "kick_left");
        if (pressed & 8) walker_skill(w.actor, "kick_right");
        if (in.robot & bound & 16) walker_skill(w.actor, "roulade");  // held: rolls on (CHAIN_WINDOW)
        if (pressed & 32) w.mouth_open = w.mouth_open > 0.5f ? 0.0f : 1.0f;
        if (in.robot) w.manual_left = 2.0f;
        w.robot_held = in.robot;
      }
      sense_walker(w);
      think_walker(w, kControlPeriod);
      play_walker(w, kControlPeriod);  // Kern's learned play layer (ball, sock), when engaged
      f32 cmd[3] = {0, 0, 0}, head[4] = {0, 0, 0, 0};
      if (w.manual_left > 0) {
        // (robotd-params PadDriveParams::scale: forward deflection onto the upper limit, back onto the lower)
        const f32 y = clamp(in.move_y, -1.0f, 1.0f), x = -clamp(in.move_x, -1.0f, 1.0f);
        cmd[0] = w.rollers ? (y >= 0 ? y * kRollerVxMax : -y * kRollerVxMin) : y * kMaxForward;
        cmd[2] = x * (w.rollers ? kRollerVyaw : kMaxTurn);
      } else if (w.drive_left != 0) {
        std::memcpy(cmd, w.drive_cmd, sizeof cmd);
      } else if (w.autonomous || w.soccer_on) {
        std::memcpy(cmd, w.auto_cmd, sizeof cmd);
      }
      bool steered = false;  // something asks the head for a pose this tick
      f32 head_alpha = kCommandAlpha, body_target[3] = {0, 0, 0};
      bool body_active = false;
      const bool brain = w.autonomous && w.manual_left <= 0 && w.drive_left == 0;
      if (w.look_left != 0) { head[2] = w.look_cmd[0]; head[1] = w.look_cmd[1]; head[0] = w.look_neck; steered = true; }
      else if ((w.autonomous || w.soccer_on) && w.manual_left <= 0) {
        std::memcpy(head, w.auto_head, sizeof head);
        head_alpha = w.auto_head_alpha;  // autod sends its own rate with robot.head
        for (f32 v : head) steered = steered || v != 0;
      }
      if (brain && w.auto_body_active) {  // robot.pose: the twist is zeroed while the body poses
        body_active = true;
        std::memcpy(body_target, w.auto_body, sizeof body_target);
        cmd[0] = cmd[1] = cmd[2] = 0;
      }
      cmd[0] = w.rollers ? clamp(cmd[0], kRollerVxMin, kRollerVxMax) : clamp(cmd[0], -kMaxForward, kMaxForward);
      cmd[1] = clamp(cmd[1], -kMaxStrafe, kMaxStrafe);
      cmd[2] = clamp(cmd[2], -kMaxTurn, kMaxTurn);
      for (int i = 0; i < 4; ++i) head[i] = clamp(head[i], -kHeadRange[i], kHeadRange[i]);
      const f32 vx_before = w.command[0];
      for (int i = 0; i < 3; ++i) w.command[i] += (w.script_timing ? 1.0f : kCommandAlpha) * (cmd[i] - w.command[i]);
      // robotd main.rs ramp(): the EMA, then at most accel * dt of change (on skates, forward only).
      if (w.rollers && !w.script_timing) w.command[0] = vx_before + clamp(w.command[0] - vx_before, -kRollerAccelVx * kControlPeriod, kRollerAccelVx * kControlPeriod);
      for (int i = 0; i < 4; ++i) w.head[i] += head_alpha * (head[i] - w.head[i]);
      // Body pose (robotd: glides at the command rate while held, snaps back when let go).
      for (int i = 0; i < 3; ++i) w.body[i] = body_active ? w.body[i] + kCommandAlpha * (body_target[i] - w.body[i]) : 0.0f;
      // Still, as robotd decides it: nothing asks it to move or is moving it, nobody has steered the
      // head lately, it is upright. Then the idle look-around rides on the smoothed head command.
      if (w.play && w.play->engaged) steered = true;  // the play layer steers the head even when it holds it straight
      w.head_age = steered ? 0.0f : w.head_age + kControlPeriod;
      // A move running (a pick, a kick, sitting) is not standing still.
      // (the Lehrer's walking network: no idle look-around of the daemon - the head as in training)
      // (on skates none at all: robotd-params IdleParams::enabled_in - roller.onnx folds under a head
      // command it was not trained with)
      bool still = !w.gait && !w.rollers && !w.sensors.fallen && !w.pickup.paused && cmd[0] == 0 && cmd[1] == 0 && cmd[2] == 0 && w.pick_phase < 0 && w.skill < 0 && w.sit == WalkerBrain::Sit::up;
      for (f32 v : w.command) still = still && std::fabs(v) < 1e-3f;
      f32 idle[4];
      idle_walker(w, still, kControlPeriod, idle);
      f32 head_cmd[4];
      for (int i = 0; i < 4; ++i) head_cmd[i] = clamp(w.head[i] + idle[i], -kHeadRange[i], kHeadRange[i]);
      // The mouth (robotd: not part of any policy): what was asked, or the idle yawn.
      // -5..30 deg (pressed shut at the limit): asked for, the call, the trigger held, the yawn.
      const f32 auto_mouth = w.autonomous && w.manual_left <= 0 ? w.auto_mouth : 0.0f;
      if (w.mouth) w.mouth->servo_target = mouth_target(max_of(max_of(max_of(w.mouth_open, w.idle_mouth), auto_mouth), max_of(w.beak_trigger, w.beak_open > 0 ? 1.0f : 0.0f)));
      w.beak_open = max_of(0.0f, w.beak_open - kControlPeriod);
      w.manual_left = max_of(0.0f, w.manual_left - kControlPeriod);
      if (w.drive_left > 0) w.drive_left = max_of(0.0f, w.drive_left - kControlPeriod);  // < 0 holds until the next command
      if (w.look_left > 0) w.look_left = max_of(0.0f, w.look_left - kControlPeriod);

      // (fed as Pollen's script feeds it, set_walker_script_timing: gyro and attitude of the state the last
      // physics step started with - MuJoCo's sensor data and xquat after a step are from before its integration)
      const Quat tq = w.fed ? w.feed.attitude : w.script_timing ? w.trunk_before : physics_.pose(w.trunk).rotation;
      const Quat qi{-tq.x, -tq.y, -tq.z, tq.w};
      f32 obs[61] = {};
      const Vec3 gyro = w.fed ? w.feed.gyro : qi.rotate(w.script_timing ? w.spin_before : physics_.angular_velocity(w.trunk)) * slow;  // trunk frame, real rad/s
      const Vec3 gravity = qi.rotate({0, 0, -1});
      obs[0] = gyro.x; obs[1] = gyro.y; obs[2] = gyro.z;
      obs[3] = gravity.x; obs[4] = gravity.y; obs[5] = gravity.z;
      // The robot's own IMU chain, simulated (a fed robot's readings have been through the real one)
      if (w.imu_median && !w.fed) median_of_three(obs, w.imu_before, w.imu_readings++ > 0);
      f32 speed[kJoints];
      for (i32 j = 0; j < kJoints; ++j) {
        obs[6 + j] = (w.fed ? w.feed.joint[j] : encoder_angle(physics_, w.joint[j]->joint, w.script_timing && w.joint[j]->play)) - kDuckLinks[j + 1].home;
        speed[j] = w.fed ? w.feed.joint_speed[j] : encoder_speed(physics_, w.joint[j]->joint, w.script_timing && w.joint[j]->play) * slow;
        obs[20 + j] = w.script_timing ? speed[j] : w.joint_speed[j];  // one control tick old, as in training
        obs[34 + j] = w.action[j];
      }
      std::memcpy(w.joint_speed, speed, sizeof speed);
      // What the servos work against, for their sound: each one's torque (the servo law Box3D
      // solves: stiffness x error up to the stall torque, minus damping x speed) as a share of its
      // stall torque, and that times its speed - the mechanical power it puts out.
      w.servo_strain = w.servo_drive = w.servo_speed = 0;
      for (i32 j = 0; j < kJoints; ++j) {
        const SimJoint& sj = *w.joint[j];
        const f32 tmax = max_of(1e-6f, sj.servo_torque);
        const f32 err = sj.servo_target - physics_.joint_angle(sj.joint);
        const f32 tau = clamp(sj.servo_stiffness * err, -tmax, tmax) - sj.servo_damping * physics_.joint_speed(sj.joint);
        const f32 share = min_of(1.5f, std::fabs(tau) / tmax);
        w.servo_strain += share / kJoints;
        w.servo_drive += share * std::fabs(speed[j]);
        w.servo_speed += std::fabs(speed[j]);
      }
      for (int i = 0; i < 3; ++i) obs[48 + i] = w.command[i];
      for (int i = 0; i < 4; ++i) obs[51 + i] = head_cmd[i];
      // body command: x, y, yaw stay 0 (unbound in training); z, roll, pitch carry the pose
      obs[57] = w.body[0];
      obs[58] = w.body[1];
      obs[59] = w.body[2];
      // ---- robotd's pick-up watch (robotd pickup.rs Watch::tick): only while the walking and
      // standing networks have the robot - a move, a sit, roller skates (the model never saw
      // wheels) or the Lehrer's learner own it outright, end a pause and forget the window.
      // ---- robotd's answer to a fall (main.rs, the block "limp_fall"; duck-control fall.rs), in its
      // order: the fall sequence, the stand-up watch, the park. The Lehrer's learner and Pollen's
      // simulator script (set_walker_script_timing) have the robot without a daemon, and so does the
      // Lehrer's walking network on its stage (set_walker_gait): what it does is the network's alone.
      WalkerBrain::Fall& fl = w.fall;
      using FallPhase = WalkerBrain::Fall::Phase;
      const bool daemon = !w.external && !w.script_timing && !w.gait;
      const bool owned = w.skill >= 0 || w.pick_phase >= 0 || w.sit != WalkerBrain::Sit::up;  // controller.busy() || is_sitting()
      const f32 gyro_rate = length(gyro);
      auto measured = [&](f32 out[kJoints]) { for (i32 j = 0; j < kJoints; ++j) out[j] = obs[6 + j] + kDuckLinks[j + 1].home; };
      auto forget_fall = [&] { fl.falling_for = fl.upright_for = 0; fl.armed = false; };  // FallPredictor::reset
      auto pose_from_here = [&] { fl.phase = FallPhase::posing; fl.since = 0; measured(fl.from); };
      if (!daemon) {
        fl = {};
      } else {
        switch (fl.phase) {
          case FallPhase::idle: {
            // A roulade tips the robot over on purpose, a ground pick pitches it forward, a sit is
            // not a fall; and a robot that is already down has no fall left to catch.
            if (fl.was_driving && !w.sensors.fallen && !owned) {
              // FallPredictor::observe: armed once it has stood inside the tilt gate; fires when it is
              // tilted past the gate, still tipping (the rate of gravity z from the gyro: -(w x g).z)
              // and will be past the fall limit after the lookahead, for the debounce.
              if (gravity.z <= kLimpTiltZ) {
                fl.upright_for += kControlPeriod;
                if (fl.upright_for >= kLimpArm - 1e-4f) fl.armed = true;
              } else {
                fl.upright_for = 0;
              }
              const f32 rate = -(gyro.x * gravity.y - gyro.y * gravity.x);
              const bool going_down = gravity.z > kLimpTiltZ && rate > 0 && gravity.z + rate * kLimpLookahead > kLimpPredictZ;
              if (!going_down || !fl.armed) {
                fl.falling_for = 0;
              } else if ((fl.falling_for += kControlPeriod) >= kLimpDebounce - 1e-4f) {
                forget_fall();
                fl.phase = FallPhase::limp;  // "falling - going limp to land soft"
                fl.since = fl.still_for = 0;
              }
            } else {
              forget_fall();
            }
            break;
          }
          case FallPhase::limp: {
            // Landing::observe: the limp ends when the robot has gone still (the gyro, debounced), or
            // at the latest after limp_fall_max_ms - then from where it lies back to the standing pose.
            fl.since += kControlPeriod;
            fl.still_for = gyro_rate < kLimpStillRate ? fl.still_for + kControlPeriod : 0.0f;
            if (fl.still_for >= kLimpStill - 1e-4f || fl.since >= kLimpMax - 1e-4f) pose_from_here();
            break;
          }
          case FallPhase::posing: {
            fl.since += kControlPeriod;
            if (fl.since >= kLimpPose - 1e-4f) {  // "posed - handing back to the standing policy"
              fl.phase = FallPhase::idle;
              forget_fall();
            }
            break;
          }
        }
        // A stand-up that stalls (StandUp): the policy has limp_fall_standup_ms from taking the robot
        // to having it up - inside the tilt gate for limp_fall_arm_ms. If not: posed back to standing
        // and handed over again, limp_fall_standup_retries times; then parked.
        if (fl.watching) {
          if (owned) {
            fl.watching = false;  // a skill, a sit: somebody else has the robot
          } else if (fl.phase != FallPhase::idle || !fl.was_driving) {
            fl.watch_for = fl.watch_upright_for = 0;  // posing for a retry, limp, paused: not the policy failing
          } else {
            fl.watch_for += kControlPeriod;
            fl.watch_upright_for = gravity.z <= kLimpTiltZ ? fl.watch_upright_for + kControlPeriod : 0.0f;
            if (fl.watch_upright_for >= kLimpArm - 1e-4f) {
              fl.watching = false;  // up
            } else if (fl.watch_for >= kStandUpTimeout - 1e-4f) {
              if (fl.retries < kStandUpRetries) {
                ++fl.retries;  // "stand-up stalled - posing back to standing and handing over again"
                fl.watch_for = fl.watch_upright_for = 0;
              } else {
                fl.watching = false;  // "still stalled - parking at the home pose"
                fl.parked = true;
                fl.on_feet_for = 0;
              }
              pose_from_here();
              forget_fall();
            }
          }
        }
        // Parked: stiff at the home pose, the policy off, until somebody has stood it on its feet -
        // upright and still for limp_fall_standup_resume_ms.
        if (fl.parked && fl.phase == FallPhase::idle) {
          fl.on_feet_for = gravity.z <= kLimpTiltZ && gyro_rate < kLimpStillRate ? fl.on_feet_for + kControlPeriod : 0.0f;
          if (fl.on_feet_for >= kStandUpResume - 1e-4f) fl.parked = false;
        }
      }
      const bool in_limp_fall = fl.phase != FallPhase::idle;
      if (in_limp_fall)
        for (int i = 0; i < 3; ++i) w.command[i] = 0;  // the twist is held at zero through the whole sequence
      // The firmware's gain: soft while it falls, softened while it is posed, else the policy's. robotd's
      // gains are an XL330's; another servo's motor model gets the same share of its own gain.
      for (i32 j = 0; j < kJoints; ++j) {
        const f32 kp = w.joint[j]->motor ? w.joint[j]->motor->kp : kPolicyGain;
        w.joint[j]->motor_state.gain = fl.phase == FallPhase::limp ? kp * kLimpGain / kPolicyGain : fl.phase == FallPhase::posing ? kp * kLimpPoseGain / kPolicyGain : 0.0f;
      }

      WalkerBrain::Pickup& pk = w.pickup;
      const PickupDetector* detector = pickup_detector();
      // (robotd: the limp-fall and the park own the robot outright, like a move or a sit.)
      // robotd's [pickup] enabled, and Kern's "auto": the detector knows Pollen's robot under Pollen's
      // networks. Under the alpha gait's walking network of the Lehrer's it pauses the walking duck now and
      // then (measured: docs/walker.md, "In der Hand"), so there it watches only while the gait's stand
      // network has the duck - without a command: a duck lifted as it stands is still held (else the stand
      // network, with nothing under its feet, throws the legs about; measured for Pollen's alpha_stand and
      // for the Lehrer's HD-1910 one). Under the Lehrer's velstand for the HD-1910 it watches throughout:
      // it paused none of 40 walks, and without it the lifted duck's legs swing 1.37 rad (measured 18.12.2026).
      bool enabled = w.pickup_watch == WalkerBrain::PickupWatch::on;
      if (w.pickup_watch == WalkerBrain::PickupWatch::automatic) {
        const std::shared_ptr<const WalkerPolicy> walks = w.network(w.alpha_gait ? "alpha_walking.onnx" : "velstand.onnx");
        const f32 twist = std::sqrt(w.command[0] * w.command[0] + w.command[1] * w.command[1] + w.command[2] * w.command[2]);
        const bool stand_network_has_it = w.alpha_gait && twist <= kStandingThreshold && w.network("alpha_stand.onnx");
        enabled = !walks || walks->meta("lehrer").empty() || !w.alpha_gait || stand_network_has_it;
      }
      const bool watching = detector && enabled && !w.rollers && !w.external && !w.gait && w.skill < 0 && w.pick_phase < 0 && w.sit == WalkerBrain::Sit::up && !in_limp_fall && !fl.parked;
      if (!watching) {
        pk.paused = false;
        pk.run = pk.filled = pk.next = 0;
        pk.paused_for = 0;
        pk.has_previous = false;
        pk.p_held = -1;
      } else if (pk.has_previous) {
        // The row (pickup.rs features): gyro, gravity, joints minus home, their speeds, the target
        // commanded the previous tick minus home, |current| (not read by the shipped model: 0 here),
        // whether that target was a pause target.
        f32* row = pk.rows + static_cast<std::size_t>(pk.next * kPickupFeatures);
        std::memcpy(row, obs, 20 * sizeof(f32));
        for (i32 j = 0; j < kJoints; ++j) {
          row[20 + j] = speed[j];
          row[34 + j] = pk.previous_target[j] - kDuckLinks[j + 1].home;
          row[48 + j] = 0;
        }
        row[62] = pk.previous_paused ? 1.0f : 0.0f;
        pk.next = (pk.next + 1) % kPickupWindow;
        pk.filled = std::min(pk.filled + 1, kPickupWindow);
        if (pk.filled == kPickupWindow) {  // only complete windows: a padded one is out of distribution
          f32 window[kPickupWindow * kPickupFeatures];
          for (i32 k = 0; k < kPickupWindow; ++k)
            std::memcpy(window + k * kPickupFeatures, pk.rows + ((pk.next + k) % kPickupWindow) * kPickupFeatures, kPickupFeatures * sizeof(f32));
          pk.p_held = detector->run(window);
          // The latch (pickup.rs Latch::update).
          if (pk.paused) pk.paused_for += kControlPeriod;
          const bool toward = pk.paused ? pk.p_held < kPickupResumeBelow && pk.paused_for >= kPickupMinPause - 1e-4f : pk.p_held > kPickupPauseAbove;
          pk.run = toward ? pk.run + 1 : 0;
          if (pk.run >= (pk.paused ? kPickupResumeTicks : kPickupPauseTicks)) {
            pk.run = 0;
            pk.paused = !pk.paused;
            pk.paused_for = 0;
            if (pk.paused) std::memcpy(pk.from, pk.previous_target, sizeof pk.from);
          }
        }
      }
      // The policy drives unless the fall sequence, the park or a hand has the robot (robotd: driving).
      const bool driving = !in_limp_fall && !fl.parked && !pk.paused;
      auto reset_controller = [&] {
        // robotd: controller.reset - no stale action in the observation, no low-pass anchored where
        // the robot was before.
        std::fill(std::begin(w.action), std::end(w.action), 0.0f);
        for (i32 j = 0; j < kJoints; ++j) obs[34 + j] = 0;
        w.has_previous = false;
      };
      if (daemon && driving && !fl.was_driving) {
        if (fl.stopped_for >= kResetAfterPause - 1e-4f) reset_controller();
        // Every time the policy takes the robot, watch it get up (one that stands passes at once).
        // Kept across a retry's own hand-back, or the retries would never run out.
        if (!fl.watching) {
          fl.watching = true;
          fl.watch_for = fl.watch_upright_for = 0;
          fl.retries = 0;
        }
      }
      fl.stopped_for = driving ? 0.0f : fl.stopped_for + kControlPeriod;
      fl.was_driving = daemon && driving;
      if (fl.phase == FallPhase::limp) {
        // Limp: the joints are commanded where they already are, at the limp gain - following the
        // measurement is what makes it soft.
        measured(w.target);
        w.driving = "limp_fall";
      } else if (fl.phase == FallPhase::posing) {
        // From where it landed back to the standing pose, a linear ramp, at the softened gain.
        const f32 t = clamp(fl.since / kLimpPose, 0.0f, 1.0f);
        for (i32 j = 0; j < kJoints; ++j) w.target[j] = fl.from[j] + (kDuckLinks[j + 1].home - fl.from[j]) * t;
        w.driving = "limp_pose";
      } else if (fl.parked) {
        for (i32 j = 0; j < kJoints; ++j) w.target[j] = kDuckLinks[j + 1].home;  // hold = the home pose
        w.driving = "held";
      } else if (pk.paused) {
        // Held: ramp from the last target to the pause pose, at the policy gain; no network runs.
        const f32 t = clamp(pk.paused_for / kPickupRamp, 0.0f, 1.0f);
        for (i32 j = 0; j < kJoints; ++j) {
          const f32 pose = kDuckLinks[j + 1].home + kPickupPausePose[j];
          w.target[j] = pk.from[j] + (pose - pk.from[j]) * t;
        }
        w.driving = "held";
      } else {
        // Put down, or without a daemon (the Lehrer's learner, Pollen's script): the networks start
        // fresh after a pause (robotd: controller.reset).
        if (pk.was_paused && !daemon) reset_controller();
        run_controller(w, obs);
      }
      pk.was_paused = pk.paused;
      // The next row pairs its reading with this command.
      std::memcpy(pk.previous_target, w.target, sizeof pk.previous_target);
      pk.previous_paused = pk.paused;
      pk.has_previous = watching;
      std::memcpy(w.last_obs, obs, sizeof w.last_obs);
    }
    // ---- every physics step: the servos get the command sent `delay` steps ago ------------------
    w.pending.erase(w.pending.begin());
    w.pending.emplace_back(w.target, w.target + kJoints);
    // (a lag set for this step, set_walker_lag: that many steps back from the newest, and no further
    // than the commands sent since the start)
    std::size_t sent = 0;  // the oldest: `delay` steps ago
    if (w.lag >= 0) {
      w.lag_sent = min_of(w.lag_sent + 1, w.delay + 1);
      sent = static_cast<std::size_t>(w.delay - min_of(w.lag, w.lag_sent - 1));
    }
    for (i32 j = 0; j < kJoints; ++j) w.joint[j]->servo_target = w.pending[sent][static_cast<std::size_t>(j)];
    ++w.step;
  }
}

void GameWorld::drive_servos(f32 h) {
  // One battery per robot: what its servos' motors asked for in the last step (N*m, real), for each of them.
  std::unordered_map<const SimJoint*, f32> bus_load;
  for (const auto& w : walkers_) {
    f32 load = 0;
    for (i32 j = 0; j < kJoints; ++j)
      if (w->joint[j] && w->joint[j]->motor) load += std::fabs(w->joint[j]->motor_state.asked);
    if (w->mouth && w->mouth->motor) load += std::fabs(w->mouth->motor_state.asked);
    for (i32 j = 0; j < kJoints; ++j)
      if (w->joint[j]) {
        bus_load[w->joint[j]] = load;
        w->joint[j]->motor_state.encoder_at_motor = w->script_timing;
      }
    if (w->mouth) bus_load[w->mouth] = load;
  }
  for (auto& sj : joints_) {
    if (!sj->servo || sj->broken || !sj->joint.valid()) continue;
    bool posing = false;
    for (const auto& w : walkers_) {
      if (!w->pose_edit) continue;
      i32 joint = -1;
      if (w->mouth == sj.get()) joint = kJoints;
      else for (i32 j = 0; j < kJoints; ++j)
        if (w->joint[j] == sj.get()) { joint = j; break; }
      if (joint < 0) continue;
      posing = true;
      if (grab_.active() && grab_.body() == sj->b) {
        // One limb is free *only while it is being dragged* by the real
        // Box3D motor mouse joint. Joint limits continue to constrain it.
        // It moves against joint friction: a motor at speed 0 with a limited torque (Erin Catto's
        // joint friction) - a share of the most the hand can turn the hinge with, its strongest
        // pull times its lever about the axis. So the hand always wins, on a heavy head as on a
        // light link, and where the hand rests the limb rests: no swinging on at the grab's spring.
        physics_.set_joint_spring(sj->joint, 0, 0, 0);
        physics_.set_joint_motor(sj->joint, true, 0, kPosingFriction * grab_.max_force() * physics_.hinge_lever(sj->joint, grab_.anchor()));
      } else if (w->pose_servo && joint < kJoints) {
        // A pose being shown: the servo's own law takes the joint there, as on the robot.
        servo_step(physics_, sj->joint, w->pose_hold[joint], sj->servo_stiffness, sj->servo_damping,
                   sj->servo_friction, sj->servo_torque);
      } else {
        // The other joints, and the released limb, stay put instead of
        // floating/gliding away in zero gravity. This is editor-only.
        const f32 target = joint == kJoints ? w->pose_mouth_hold : w->pose_hold[joint];
        servo_step(physics_, sj->joint, target, sj->servo_stiffness * 5.0f,
                   sj->servo_damping * 4.0f, sj->servo_friction * 4.0f,
                   sj->servo_torque * 12.0f);
      }
      break;
    }
    if (!posing && sj->motor) {
      // Its motor model: the battery sags under what all servos on it gave in the last step.
      const auto bus = bus_load.find(sj.get());
      sj->motor_state.voltage = sj->motor_voltage;
      sj->motor_state.voltage_drop = sj->motor_voltage_drop;
      sj->motor_state.friction_scale = sj->motor_friction_scale;
      sj->motor_state.voltage_limit = sj->motor_voltage_limit;
      const f32 torque = servo_motor_step(physics_, sj->joint, sj->servo_target, *sj->motor, sj->motor_state, bus != bus_load.end() ? bus->second : std::fabs(sj->motor_state.asked),
                                          sj->motor_scale, h, sj->motor_invweight);
      (void)torque;
    } else if (!posing) {
      // (Without a motor model the servo's stiffness is the firmware's gain: a gain the daemon
      // lowers lowers it by the same share.)
      const f32 gain = sj->motor_state.gain > 0 ? sj->motor_state.gain / kPolicyGain : 1.0f;
      servo_step(physics_, sj->joint, sj->servo_target, sj->servo_stiffness * gain,
                 sj->servo_damping, sj->servo_friction, sj->servo_torque);
    }
    if (posing) sj->motor_state = {};  // (a posed joint was not on its motor: it starts anew)
  }
}

}  // namespace kern::game
