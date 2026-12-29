// Walkers: articulated robots on hinge servos, driven by a control policy (see src/game/walker.cpp
// and docs/walker.md).
#pragma once

#include <array>
#include <iterator>
#include <string>
#include <vector>

#include "kern/game/level.h"

namespace kern::game {

/// The Micro Duck is built this many times its real size, with every quantity converted by its
/// dimension (lengths x S, time x sqrt S, masses x S^3): a change of units, not of the robot
/// (docs/walker.md "Skala"). KERN_WALKER_SCALE builds another scale to prove exactly that: the
/// reference run is the same bit for bit at 1, 4 and 16 (CI job "skala").
#ifndef KERN_WALKER_SCALE
#define KERN_WALKER_SCALE 4
#endif
constexpr f32 kWalkerScale = KERN_WALKER_SCALE;
/// sqrt(kWalkerScale): simulated time runs this much slower than real time. A power of four keeps
/// both factors powers of two, so that the conversion is exact in floating point.
constexpr f32 kWalkerSlow = KERN_WALKER_SCALE == 1 ? 1.0f : KERN_WALKER_SCALE == 4 ? 2.0f : KERN_WALKER_SCALE == 16 ? 4.0f : 0.0f;
static_assert(kWalkerSlow > 0, "KERN_WALKER_SCALE must be 1, 4 or 16");
/// Box3D's tolerances are fixed lengths of its own unit (linear slop 5 mm, speculative distance
/// 20 mm, AABB margins): the robot is simulated with them at a quarter of that in its real size
/// (1.25 mm, 5 mm). At scale 4 that is Box3D as it comes; a build at another scale sets Box3D's
/// length unit to match (physics::set_length_units(kWalkerLengthUnits) at program start).
constexpr f32 kWalkerLengthUnits = kWalkerScale / 4;
/// The fixed physics rate a walker's controller is built for: the Micro Duck was trained at 200 Hz
/// physics / 50 Hz control in real time, a policy step every 4 physics steps (100 Hz at scale 4).
constexpr f32 kWalkerStepHz = 200 / kWalkerSlow;
/// Box3D sub-steps per fixed step for a walker. The robot itself is solved once per step (its joints
/// as a tree, docs/physics.md 5a); the sub-steps then only hold its joints together while Box3D
/// integrates, and carry everything else in the world (balls, socks). Measured against Pollen's
/// simulator (docs/referenzvergleich.md, "Teilschritte"): with 64, 16 or 8 the comparison is the
/// same, with 4 a check fails. (64 it was while the rotor rows still converged over the sub-steps.)
constexpr i32 kWalkerSubsteps = 16;

/// What of a Micro Duck collides: one of Pollen's collision models (tools/referenz/kollisionen.py
/// compares each with Kern's duck; docs/walker.md).
enum class DuckCollisions : u8 {
  /// The whole robot as it touches the world: the soles, the XL330 housings, the beak's pads and the
  /// printed parts a fallen duck lies on touch the floor and each other; the trunk, head and beak never
  /// touch their own robot. Kern's own (Pollen's robot_groundcontact.xml has the housings visual only):
  /// the Studio's duck, the robot's, the Lehrer stage's.
  scene,
  /// As the velocity recipe trains (robot_walk.xml): only its two soles touch the floor. Of the robot's
  /// own parts that model collides the battery holder on the trunk and the two lower legs with one
  /// another (and the soles with each other); mjlab's FULL_COLLISION changes nothing of that. Kern has
  /// exactly these: nothing more, nothing less (docs/walker.md, self-collision).
  walking,
  /// As the velstand recipe trains (robot_allcollisions.xml): every printed part, housing and sole
  /// touches the floor and every part of the robot but its own link's, its parent's and children's,
  /// and the one pair Pollen excludes (neck_pitch / jaw_soft) - friction 1, the housings condim 1
  /// (they grip the floor and the printed parts, they slide on each other), the soles priority 1. The
  /// battery holder (class self_collision_only) touches nothing there.
  all,
  /// As the stand-up recipe trains (MICRODUCK_STANDUP_ROBOT_CFG: robot_groundcontact.xml through mjlab's
  /// FULL_COLLISION): the two soles and the printed parts of that model - the trunk's frame (np_f970),
  /// both hips, both lower legs, the head's two shells and the beak's frame - touch the floor and each
  /// other, but for parent and child (MuJoCo's rule); friction 1, condim 3, the soles priority 1. The
  /// housings and the beak's pads touch nothing.
  standup,
};

/// Micro Duck (Pollen Robotics' biped, from the MJCF its walking policy was trained on) as actors
/// in the catalog's convention: [0] is the trunk (a walker controller); `parent` and joint targets
/// are list index + 1; positions are relative to the parent.
/// rollers: wearing the roller skates (rollers model: blades and four free wheels).
/// play: with gear play at every servo joint (JointComponent::play: +-1 degree), as the robot has it
/// and as Pollen trains its policies (the model's backlash hinges; the Lehrer trains with it,
/// docs/lehrer.md). Without, the default: Pollen's scene for its CPU simulator, where it tries its
/// policies - the Studio's duck. The reference comparison runs both (docs/referenzvergleich.md). The
/// skates have none (the simulator's numbers for their model with play are not taken over).
/// collisions: which of Pollen's collision models it has (DuckCollisions).
std::vector<Actor> micro_duck_actors(bool rollers = false, bool play = false, DuckCollisions collisions = DuckCollisions::scene);
/// What of that duck can collide, for the comparison with Pollen's model (kern_lehrer --kollisionen,
/// tools/referenz/kollisionen.py): each collider of its links as micro_duck_actors builds it - the
/// MJCF body of its link, the geom's name or its mesh, its collision channels, friction and priority -
/// and the pairs of links that never collide (a joint between them). Two colliders of different links
/// meet when each one's category is in the other's mask (Box3D's filter); the floor is category 1.
struct DuckCollider {
  std::string body, part;
  u32 category = 1, mask = 0xffffffffu;
  f32 friction = 0;
  i32 priority = 0;
  i32 condim = 3;
};
struct DuckCollisionSet {
  std::vector<DuckCollider> colliders;
  std::vector<std::array<std::string, 2>> never;
};
DuckCollisionSet micro_duck_collision_set(bool play = false, DuckCollisions collisions = DuckCollisions::scene);
/// The folds a sock is made of (micro_duck_sock_actors: that many actors, the first the parent).
constexpr i32 kSockLumps = 9;
/// Where in the ground pick's phase (0..1 over its 4 s) the beak is open: it opens on the way down
/// and bites as it arrives at the bottom (the beak tip is within a millimetre of its lowest from
/// phase 0.30; measured with kern_lehrer --biss-fenster, docs/walker.md section 12).
constexpr f32 kPickBeakOpen = 0.04f, kPickBeakClose = 0.30f;
/// A part's contact points on flat ground, by name (ColliderComponent::contact_model), real size:
/// `points` x, y, z per point in the collider's space; point i's neighbours along the edges of the
/// points' convex hull are edges[edge_start[i]], edges[edge_start[i] + 1], ... up to the first -1.
/// physics::ShapeSettings::contact_points says what they do. The Micro Duck's soles, as Pollen's
/// simulator holds them: "micro_duck/left_foot_collision", "micro_duck/right_foot_collision"; the
/// skates' tyres: "micro_duck/passive_LF_wheel" (LR, RF, RR). The soles pick their points as MuJoCo
/// Warp does, the simulator Pollen trains in (band 1 mm, physics::ShapeSettings::contact_band); the
/// tyres as MuJoCo itself does (not yet checked against Warp, walker.cpp contact_model). The same name
/// with kCpuMuJoCoContacts appended picks them as MuJoCo itself does (mjc_PlaneConvex, spacing): Pollen's
/// own check of a policy (scripts/infer_policy.py) and with it the reference comparison (tools/referenz).
struct ContactModel {
  Span<const f32> points;
  Span<const u16> edge_start;
  Span<const i16> edges;
  f32 spacing = 0;   // metres: how far the further contact points are from the first at least (band 0)
  f32 band = 0;      // metres: > 0 MuJoCo Warp's rule, the points at most this far above the deepest
};
inline constexpr const char* kCpuMuJoCoContacts = "@mujoco";
/// Every contact model in `level` as MuJoCo itself (not Warp) picks the points: for comparisons with
/// Pollen's CPU simulator.
void use_cpu_mujoco_contacts(Level& level);
const ContactModel* contact_model(const std::string& name);

/// Sets a level's world up for a walker: the step rate and sub-steps above, and Box3D's contact
/// softness in the robot's units (real 60 Hz and 1.5 m/s: at scale 4 Box3D's own 30 Hz and 3 m/s).
void set_walker_world(Level& level);
/// Adds a Micro Duck to `level` standing at `at` (its trunk on the floor plane at z = 0 when at.z is
/// 0) and sets the level's world up for it (set_walker_world); returns the trunk's id.
ActorId add_micro_duck(Level& level, Vec3 at, bool rollers = false, bool play = false, DuckCollisions collisions = DuckCollisions::scene);
/// Kern's jump (trained in Kern, docs/lehrer.md): one jump in kJumpSeconds. Its network sees the
/// move's phase t / kJumpSeconds as cos and sin in observation slots kJumpPhaseSlot and the next (the
/// body command's x and y, which Pollen's networks never use); the rest of the command is 0.
constexpr f32 kJumpSeconds = 2.0f;
constexpr i32 kJumpPhaseSlot = 55;

/// The links whose centre of mass Pollen's recipes vary beside the trunk's, each by its own draw
/// (HEAD_BODY_NAMES: neck, neck_pitch, yaw_roll_motion, jaw_soft - and bearing_roll, the right hip's yaw
/// link, which Pollen notes is there by mistake and keeps).
constexpr i32 kDuckHeadComLinks[] = {6, 7, 8, 9, 10};
/// A variation of the Micro Duck's build for training (domain randomisation as in Pollen's recipes):
/// trunk mass and inertia scaled together, the centres of mass of the trunk and of kDuckHeadComLinks
/// moved (real metres). The servos vary through their device profile (servo.h: set_micro_duck_servo).
struct DuckVariation {
  f32 trunk_mass = 1;
  Vec3 trunk_com, head_com[std::size(kDuckHeadComLinks)];
};
/// Applies `v` to the duck whose trunk is `trunk` in `level` (as add_micro_duck laid it out).
void vary_micro_duck(Level& level, ActorId trunk, const DuckVariation& v);
/// Lays the duck whose trunk is `trunk` in `level` out in another pose than home, before the world
/// starts: its 14 servo joints at `joints` (radians, relative to home, kept within each joint's range)
/// - every link where its parents' joints carry it, every joint reading its angle, every servo's first
/// target that angle. What a simulator does by writing the joint positions at a reset (MuJoCo's qpos):
/// a duck that begins sitting, or lying with its legs anywhere (the Lehrer's stand-up starts).
void pose_micro_duck(Level& level, ActorId trunk, const f32 joints[14]);
/// A crumpled sock for the duck to pick up (seven lumps of fabric on soft springs, tagged "sock"),
/// in the same convention.
std::vector<Actor> micro_duck_sock_actors();

/// The model's numbers a training reads (Pollen's MJCF, real units): how high the trunk's origin
/// stands at home with the soles on the floor (metres), and policy joint `joint`'s range and home
/// angle (0..13 in the policy's order; radians, the MJCF angle).
f32 micro_duck_standing_height();
struct MicroDuckJoint { f32 lower = 0, upper = 0, home = 0; };
MicroDuckJoint micro_duck_joint(i32 joint);
/// The MJCF body of a link (0 the trunk, 1..14 the policy's joints', 15 the beak's lower half).
const char* micro_duck_link_name(i32 link);

/// The velstand policy (Pollen Robotics' trained network): 61 observations -> 14 joint actions.
/// Exposed for tests; the runtime calls it from GameWorld::drive_walkers.
void micro_duck_policy(const f32 observation[61], f32 action[14]);

struct WalkerPolicy;
/// velstand.onnx as built into the engine (walker_policy("velstand.onnx") returns it).
WalkerPolicy builtin_velstand_policy();

}  // namespace kern::game
