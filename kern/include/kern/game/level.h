// Levels: actors with components, the document Kern Studio edits and the
// game runtime plays (kern/game/runtime.h). Stored as JSON (".klevel").
//
// An actor has a transform relative to its parent and a fixed set of optional
// components (one mesh, light, body, controller ... and any number of
// colliders and joints). Child actors without a body of their own are welded
// into the nearest ancestor's body as a compound when the level simulates.
//
// Conventions: metres, seconds, kilograms, Z up. Rotations are stored as
// Euler angles in degrees (x roll, y pitch, z yaw; applied yaw * pitch * roll)
// like an editor rotator, colours as sRGB 0..1.
#pragma once

#include "kern/logic/logic.h"
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "kern/audio/audio.h"
#include "kern/core/json.h"
#include "kern/math/math.h"

namespace kern::game {

using ActorId = u32;  // unique within a level, 0 = none

struct KERN_BLUEPRINT_TYPE Transform {
  Vec3 position;
  Vec3 rotation;        // Euler degrees (x roll, y pitch, z yaw)
  Vec3 scale{1, 1, 1};
};

/// Quaternion of an Euler rotation in degrees (yaw * pitch * roll).
Quat euler_to_quat(Vec3 degrees);
/// Euler degrees of a quaternion (yaw in -180..180, pitch in -90..90).
Vec3 quat_to_euler(Quat q);
/// Matrix of a transform (translation * rotation * scale).
Mat4 transform_matrix(const Transform& t);
/// Decomposes a matrix without shear into a transform (scale signs stay positive).
Transform matrix_transform(const Mat4& m);

// ---- components ----

enum class KERN_BLUEPRINT_TYPE Shape : u8 { box, sphere, cylinder, cone, capsule, plane, torus, ramp, mesh };
const char* shape_name(Shape s);
bool parse_shape(std::string_view s, Shape& out);

struct MaterialDesc {
  Vec3 color{0.8f, 0.8f, 0.8f};  // sRGB
  f32 roughness = 0.6f, metalness = 0;
  Vec3 emissive{0, 0, 0};       // sRGB colour, multiplied by emissive_strength
  f32 emissive_strength = 0;
  f32 opacity = 1;              // < 1: alpha blended
  bool unlit = false, cast_shadow = true, double_sided = false;
  std::string texture;          // texture asset id ("" = none)
  f32 tiling = 1;               // texture repeats per metre (planes, boxes) or per surface
};

struct MeshComponent {
  Shape shape = Shape::box;
  Vec3 size{1, 1, 1};           // box, plane (x, y), ramp
  f32 radius = 0.5f;            // sphere, cylinder, cone, capsule, torus (major)
  f32 height = 1;               // cylinder, cone, capsule (total), torus (minor radius)
  i32 segments = 24;
  std::string asset;            // mesh: a built-in mesh ("duck/xl330", kern/game/builtin_meshes.h), scaled by size
  bool collision = true;        // generates a fitted collider when the actor has no explicit one
  // The physical material of that fitted collider (Box3D surface material; touching materials
  // combine friction as sqrt(a x b)): beside the render material, as the object's physics.
  f32 friction = 0.6f, restitution = 0, rolling_resistance = 0;
  std::string surface;          // what it is made of, where a pair has its own friction: "", cloth, tpu, floor (physics::Surface)
  MaterialDesc material;
};

struct LightComponent {
  Vec3 color{1, 0.95f, 0.85f};
  f32 intensity = 20;
  f32 range = 12;
};

enum class Motion : u8 { fixed, kinematic, dynamic };
const char* motion_name(Motion m);

struct BodyComponent {
  Motion motion = Motion::dynamic;
  f32 mass = 0;                 // kg; 0 = from the colliders' densities
  f32 linear_damping = 0, angular_damping = 0.05f, gravity_scale = 1;
  bool bullet = false, start_awake = true, allow_sleep = true;
  bool lock_linear[3] = {false, false, false};
  bool lock_angular[3] = {false, false, false};
  Vec3 linear_velocity, angular_velocity;  // initial; angular in degrees per second
  std::string impact_sound = "builtin:impact";  // played on hard hits ("" = silent)
  f32 impact_threshold = 2.5f;  // m/s approach speed for an impact sound
  // Explicit mass properties (imported robots, MJCF / URDF): the centre of mass (actor-local) and
  // the inertia tensor about it in actor axes (kg*m^2: xx yy zz xy xz yz). Used together with
  // `mass` when the diagonal is positive; otherwise the colliders' shapes and densities decide.
  Vec3 center_of_mass;
  f32 inertia[6] = {0, 0, 0, 0, 0, 0};
  bool explicit_inertia() const { return inertia[0] > 0 && inertia[1] > 0 && inertia[2] > 0; }
};

enum class ColliderShape : u8 { automatic, box, sphere, capsule, hull };
const char* collider_shape_name(ColliderShape s);

struct ColliderComponent {
  ColliderShape shape = ColliderShape::automatic;  // automatic: fitted to the mesh
  Vec3 center;                  // actor-local offset
  Vec3 rotation;                // Euler degrees
  Vec3 size{1, 1, 1};           // box
  f32 radius = 0.5f, length = 1;  // sphere, capsule (length between the cap centres, along Z)
  std::vector<Vec3> points;     // hull: its points (actor-local); empty = the hull of the actor's mesh
  f32 density = 1000, friction = 0.6f, restitution = 0, rolling_resistance = 0;
  /// MuJoCo's contact law for the collider's contact points (physics::ShapeMaterial): the point
  /// mass (kg; 0: Box3D's contact), stiffness (1/s^2), damping (1/s), impedance (solimp).
  f32 soft_mass = 0, soft_stiffness = 0, soft_damping = 0;
  f32 soft_impedance[5] = {0.9f, 0.95f, 0.001f, 0.5f, 2.0f};
  /// Hull: the points it touches flat ground with, by name (game::contact_model: the Micro Duck's
  /// soles as Pollen's simulator has them; physics::ShapeSettings::contact_points). contact_scale:
  /// the scale the collider is built at (the walkers' game::kWalkerScale); the model is real size.
  std::string contact_model;
  f32 contact_scale = 1;
  std::string surface;          // "", cloth, tpu, floor: a pair of these has its own friction (physics::Surface)
  i32 priority = 0;             // MuJoCo's geom priority: the higher one's friction is the contact's (physics::ShapeMaterial)
  i32 condim = 0;               // MuJoCo's geom condim: 1, else its default 3 (physics::ShapeMaterial::condim)
  bool sensor = false;
  u32 category = 1, mask = 0xffffffffu;  // collision channels
  i32 group = 0;
  /// Played when this collider hits something: "auto" = its body's impact sound, "" / "none" =
  /// silent. Lets parts of one body sound different (a sole steps, a plastic shell taps).
  std::string impact_sound = "auto";
};

enum class JointKind : u8 { hinge, slider, ball, fixed, distance, wheel, motor, parallel, no_collision };
const char* joint_kind_name(JointKind k);

struct JointComponent {
  JointKind kind = JointKind::hinge;
  ActorId target = 0;           // the other actor (0 = the world)
  Vec3 anchor;                  // actor-local
  Vec3 axis{0, 0, 1};           // actor-local: hinge/ball/parallel axis, slider/wheel direction
  bool collide_connected = false;
  bool enable_limit = false;
  f32 lower = -45, upper = 45;  // hinge, ball cone (upper): degrees; slider, wheel: metres; distance: min/max length
  f32 reference = 0;            // hinge: the angle (degrees) the joint reads in the pose the level builds it in
  bool enable_motor = false;
  f32 motor_speed = 0;          // degrees per second (hinge, wheel) or m/s (slider, distance)
  f32 max_motor_force = 100;    // N or N*m
  bool enable_spring = false;
  f32 spring_hertz = 4, spring_damping = 0.5f;
  f32 length = 0;               // distance joint rest length, 0 = the distance at start
  f32 break_force = 0, break_torque = 0;  // N / N*m, 0 = unbreakable
  // Stiffness of the joint's rigid rows (Box3D joint "constraint hertz" and damping ratio): how hard
  // it holds its two bodies together. 0 = the default (Box3D's 60 Hz; a servo: 240 Hz).
  f32 constraint_hertz = 0, constraint_damping = 0;
  // Hinge servo (a position-controlled motor, like a Dynamixel): torque
  //   servo_stiffness x (servo_target - angle) - servo_damping x speed, at most max_motor_force N*m,
  // with servo_friction N*m of joint friction. Box3D's joint spring and motor (GameWorld::drive_servos).
  // Hinge: the rotor inertia of a geared drive as the joint sees it (reflected inertia, MuJoCo's joint
  // armature), kg*m^2. It resists a change of the joint's speed only (physics::JointSettings::armature).
  f32 armature = 0;
  bool servo = false;
  f32 servo_target = 0;          // degrees
  f32 servo_stiffness = 50;      // N*m/rad
  f32 servo_damping = 2;         // N*m*s/rad
  f32 servo_friction = 0.1f;     // N*m
  // A motor model in place of the spring law (game::servo_motor, servo.h: "xl330-m6"): the servo's
  // firmware, battery, motor and gearbox friction in real units. servo_scale: the similarity scale the
  // joint is built at (the walkers' game::kWalkerScale), which the model converts with.
  std::string servo_motor;
  f32 servo_scale = 1;
  /// With a motor model on a joint with an armature: the joint's inverse inertia as MuJoCo takes it
  /// for the softness of its friction (dof_invweight0, 1/(kg*m^2), real). 0: from the joint itself.
  f32 servo_invweight = 0;
  /// With a motor model, this unit against it: its battery (V; 0: the model's), the battery's sag
  /// under load (V per N*m of all servos on its bus; negative: the model's) and a factor on the
  /// gearbox's friction budget. What a robot's battery and gears differ by from unit to unit.
  f32 servo_voltage = 0, servo_voltage_drop = -1, servo_friction_scale = 1;
  /// The battery the ceiling on its motor's torque is reckoned at (V; 0: its own battery) -
  /// game::ServoMotorState::voltage_limit: a robot whose battery training drew from a range has the
  /// range's top here, as Pollen's training does it.
  f32 servo_voltage_limit = 0;
  /// A hinge with an armature and no servo (a free wheel on its bearing): the bearing's friction,
  /// solved once per step with the robot's joints and contacts as MuJoCo solves its frictionloss
  /// (physics::World::set_joint_friction): at most `friction` N*m; the row takes the joint's speed
  /// away at `friction_rate` 1/s and yields with `friction_softness` 1/(kg*m^2) - in MuJoCo's terms
  /// the row's damping and (1 - d) / d x dof_invweight0.
  f32 friction = 0, friction_rate = 0, friction_softness = 0;
  /// A hinge with an armature: gear play between the drive and the link (physics::World::JointPlay,
  /// MuJoCo: a "backlash" hinge in series with the servo's). `play` degrees each way (0: none); the
  /// play's own inertia (kg*m^2) and damping (N*m*s/rad); its ends as a soft row: stiffness (1/s^2),
  /// rate (1/s), impedance, softness (1/(kg*m^2)).
  /// The drive sits on the rotor's side of the play: a servo with a motor model (servoMotor), or none
  /// (a free hinge with a bearing). A servo on the spring law turns the link itself and has no play.
  f32 play = 0, play_armature = 0, play_damping = 0;
  f32 play_stiffness = 0, play_rate = 0, play_softness = 0;
  f32 play_impedance[5] = {0.9f, 0.95f, 0.001f, 0.5f, 2.0f};
  /// A hinge with an armature and limits: its limits as MuJoCo has a joint's range
  /// (physics::World::JointSoftLimit) - a soft row of the step's solve, together with the robot's
  /// contacts: stiffness (1/s^2), rate (1/s), impedance, softness (1/(kg*m^2); 0: the rigid limit).
  f32 limit_stiffness = 0, limit_rate = 0, limit_softness = 0;
  f32 limit_impedance[5] = {0.9f, 0.95f, 0.001f, 0.5f, 2.0f};
  std::string break_sound = "builtin:break";  // played when the joint breaks ("" = silent)
};

/// soldier: a first-person shooter player (Box3D character mover, crouch, sprint,
/// aim, a weapon from its WeaponComponent, health from its HealthComponent).
/// walker: an articulated robot that walks on its own servos, driven by its control policy (the
/// Micro Duck: Pollen Robotics' trained neural network, see docs/walker.md).
enum class ControlMode : u8 { hovercar, rolling, character, flyer, vehicle, soldier, walker };
const char* control_mode_name(ControlMode m);
enum class CameraMode : u8 { chase, first_person, top_down };
const char* camera_mode_name(CameraMode m);

struct ControllerComponent {
  ControlMode mode = ControlMode::hovercar;
  f32 max_speed = 36;           // m/s
  f32 acceleration = 24;        // m/s^2
  f32 turn_rate = 130;          // degrees per second
  f32 jump_speed = 6;           // m/s, 0 = no jump
  bool boost = true;
  f32 boost_speed = 60;         // m/s with boost
  f32 hover_height = 0.6f;      // hovercar
  CameraMode camera = CameraMode::chase;
  f32 camera_distance = 12, camera_height = 4, camera_fov = 62;
  // sounds ("auto" = the movement mode's default, "" = silent)
  std::string engine_sound = "auto";  // loop, pitch and volume follow speed and throttle
  std::string jump_sound = "builtin:jump";
  std::string boost_sound = "builtin:boost";
  // soldier
  f32 crouch_speed = 2.6f;      // m/s while crouching
  f32 eye_height = 1.62f;       // m above the feet standing (crouching: 60 %)
  f32 look_sensitivity = 1;     // mouse / touch / gamepad look scale
  bool head_bob = true;
  // walker
  bool autonomous = true;       // roams on its own (camera, ToF) whenever nobody drives it
  std::string gait = "velstand";  // walking network: "velstand" (walks and stands) or "alpha" (alpha_walking + alpha_stand)
  // The robot (game::duck_robot_named): "hd1910-heavy", the Micro Duck that is built and runs Kern - what the example level
  // and the catalog give; "hd1910", one with Feetech HD-1910 servos and the model's head; "xl330", Pollen's (a level that
  // names none: they were made with it). Its joints and weight are that robot's (set_micro_duck_servos: the editor sets
  // them with this), and it walks on the networks trained for it (walker_policy_of; docs/walker.md, "Der Roboter").
  std::string servos = "xl330";
  bool rollers = false;         // wears the roller skates (roller.onnx and the crouch drive it)
  // How network outputs become servo goals: "training" (scale 1, no filter, as the networks were
  // trained) or "robot" (the robot's daemon: scale 0.9, low-pass head 0.5 / legs 0.7).
  std::string actions = "training";
  // The pause while a hand lifts it (robotd's [pickup] enabled; docs/walker.md, "In der Hand"): "on",
  // "off", or "auto" - on with Pollen's walking networks, off with one of Kern's Lehrer. The detector
  // is a network trained on Pollen's robot walking Pollen's gaits: another gait on another servo it
  // takes for a lift now and then, and a walking duck that is paused falls.
  std::string pickup = "auto";
  // Kern's own additions on top of Pollen's software, off by default (then only Pollen's runtime
  // and brain run): ball play, sock fetching, the beak opening and biting during a ground pick.
  bool kern_extras = false;
  // Its servos' command latency (real seconds; the device profile, game/servo.h).
  f32 servo_delay = 0.02f;
  // This duck as it is built, where it differs from its robot (`servos`; game::duck_build_of, set_duck_build): its whole
  // weight and its head's with neck and beak (kg), and where the head's centre of mass sits from the model's (m, forward
  // and up). NaN: the robot's own. The editor sets them (Details › Weight); another robot sets them back.
  f32 robot_mass = std::numeric_limits<f32>::quiet_NaN(), robot_head = std::numeric_limits<f32>::quiet_NaN();
  f32 robot_head_forward = std::numeric_limits<f32>::quiet_NaN(), robot_head_up = std::numeric_limits<f32>::quiet_NaN();
  // The networks it walks on where they are not its robot's (game::walker_policy_chosen; Details › Walker): a file of
  // walker_network_choices for that role, "" its robot's - the newest that passed, the ones the real duck carries.
  std::string walking_network, standup_network, velstand_network;   // alpha_walking, alpha_stand, velstand
};

enum class WeaponKind : u8 { rifle, pistol, shotgun, sniper };
const char* weapon_kind_name(WeaponKind k);

/// A hitscan weapon for soldier players (server-authoritative and lag-compensated in multiplayer).
struct WeaponComponent {
  WeaponKind kind = WeaponKind::rifle;
  f32 damage = 24;              // per hit (per pellet for shotguns)
  f32 fire_rate = 600;          // rounds per minute
  bool automatic = true;        // hold to fire
  i32 magazine = 30;
  i32 reserve = 120;            // spare rounds
  f32 reload_time = 2.0f;       // seconds
  f32 spread = 1.2f;            // degrees, hip fire while standing
  f32 aim_spread = 0.15f;       // degrees aiming down sights
  f32 recoil = 0.8f;            // degrees of view kick per shot
  f32 range = 300;              // m
  f32 headshot = 2.5f;          // damage multiplier on head colliders
  f32 impulse = 4;              // N*s on dynamic bodies that are hit
  i32 pellets = 1;              // shotgun: rays per shot
  f32 aim_fov = 42;             // degrees aiming down sights
  std::string fire_sound = "builtin:smg";
  std::string reload_sound = "builtin:reload";
};

/// Hit points: actors with health take damage from weapons (and falls for players).
/// Handling of a weapon type: damage, rate, magazine, spread and recoil.
WeaponComponent weapon_preset(WeaponKind kind);

struct HealthComponent {
  f32 max_health = 100;
  f32 armor = 0;                // absorbs damage first
  f32 regen_delay = 5;          // seconds after the last damage, 0 = no regeneration
  f32 regen_rate = 12;          // hit points per second
  bool respawn = true;          // players respawn at their spawn; others reappear in place
  f32 respawn_delay = 3;        // seconds
  f32 points = 10;              // score for the player who brings it down
  std::string hit_sound = "builtin:hit";
  std::string death_sound = "builtin:down";
  f32 explode_radius = 0;       // > 0: blows up when destroyed (impulse and damage around it)
  f32 explode_damage = 80;      // damage at the centre, falling off to 0 at the radius
};

struct PickupComponent {
  f32 points = 1;
  Vec3 burst_color{0.55f, 1.0f, 0.92f};
  f32 respawn = 0;              // seconds, 0 = gone for this run
  std::string sound = "builtin:pickup";
  f32 heal = 0;                 // health given to the collector
  i32 ammo = 0;                 // rounds added to the collector's reserve
};

enum class TriggerAction : u8 { goal, hazard, checkpoint, message, launch, teleport, damage, event };
const char* trigger_action_name(TriggerAction a);

struct TriggerComponent {
  TriggerAction action = TriggerAction::goal;
  std::string message;
  bool once = true;
  std::string sound = "auto";   // "auto" = the action's default sound, "" = silent
  f32 strength = 12;            // launch: m/s upwards (plus forward along the trigger's X); damage: hit points
  u32 target = 0;               // teleport: the actor to arrive at
};

/// A sound emitter: a looping ambience, a machine hum, a radio, a one-shot.
struct AudioComponent {
  std::string sound = "builtin:hum";  // "builtin:<name>" or an imported sound asset id
  f32 volume = 1;               // linear gain (0..4)
  f32 pitch = 1;                // playback rate
  bool loop = true;
  bool autoplay = true;         // starts with Play / Simulate
  bool spatial = true;          // 3D at the actor (false: plays 2D on its bus)
  f32 min_distance = 2;         // full volume inside (m)
  f32 max_distance = 40;        // silent beyond (m)
  audio::Rolloff rolloff = audio::Rolloff::inverse;
  audio::Bus bus = audio::Bus::sfx;
  f32 doppler = 1;              // 0 = no Doppler shift
  f32 pitch_by_speed = 0;       // extra pitch per m/s of the actor's body
  f32 delay = 0;                // seconds after the start
};

struct RotatorComponent {
  Vec3 rate{0, 0, 60};          // degrees per second about the actor's local axes
};

enum class MoverMode : u8 { sine, ping_pong, loop };
const char* mover_mode_name(MoverMode m);

struct MoverComponent {
  Vec3 offset{0, 0, 1};         // metres, relative to the start position (parent space)
  f32 period = 2;               // seconds per cycle
  f32 phase = 0;                // 0..1
  MoverMode mode = MoverMode::sine;
};

struct CityComponent {
  u32 seed = 20261022;
  i32 blocks = 7;               // blocks per side
  f32 pitch = 80;               // metres from street to street
  f32 street = 16;              // street width
  f32 max_height = 84;          // tallest building in the centre
  bool trees = true;
  i32 traffic = 22;             // cars on the lanes
  bool night_windows = true;    // lit windows at night (shader extension)
  KERN_ENGINE_ONLY std::map<u32, std::string> materials;  // generated part -> preset, independent of render batching
};

struct Actor {
  ActorId id = 0;
  std::string name;
  ActorId parent = 0;
  std::string folder;           // outliner folder ("" = top level)
  bool hidden = false;          // hidden in the editor and in game
  bool locked = false;          // not selectable in the viewport
  /// A template ("template": true): not in the world when it starts; GameWorld::spawn makes copies of it and its
  /// children (kern/docs/runtime_actors.md). It stands at the top of the level.
  bool is_template = false;
  Transform transform;          // relative to the parent
  std::vector<std::string> tags;
  std::optional<MeshComponent> mesh;
  std::optional<LightComponent> light;
  std::optional<BodyComponent> body;
  std::vector<ColliderComponent> colliders;
  std::vector<JointComponent> joints;
  std::optional<ControllerComponent> controller;
  std::optional<PickupComponent> pickup;
  std::optional<TriggerComponent> trigger;
  std::optional<RotatorComponent> rotator;
  std::optional<MoverComponent> mover;
  std::optional<CityComponent> city;
  std::optional<AudioComponent> audio;
  std::optional<WeaponComponent> weapon;
  std::optional<HealthComponent> health;
  std::optional<logic::Graph> logic;   // the actor's own logic graph (Self = this actor)
};

enum class GameGoal : u8 { none, collect_all, reach_goal, survive, score };
const char* game_goal_name(GameGoal g);

struct WorldSettings {
  /// The names of the level's collision channels, separated by commas: the first is bit 1 of a
  /// collider's category and mask (Box3D's category bits: "they should represent your application
  /// object types"), the second bit 2, the third bit 4 ... up to 32. A new collider is of the
  /// first channel and collides with all.
  std::string channels = "World";
  Vec3 gravity{0, 0, -9.80665f};
  i32 substeps = 4;
  f32 step_hz = 60;
  /// Simulated seconds per real second: how fast Play and Simulate run the world against the clock.
  /// A world built larger than life runs its physics slower (Froude: time x sqrt of the scale) - the
  /// Micro Duck's room is built kWalkerScale times its size, its time kWalkerSlow times slower, and
  /// shown at kWalkerSlow it moves as fast as the real robot. The physics is the same at any factor:
  /// only how many fixed steps a frame takes changes.
  f32 time_scale = 1;
  /// time_scale as the world runs it (1/16 to 16): the simulated seconds a real second brings.
  f32 clock_scale() const { return time_scale < 0.0625f ? 0.0625f : time_scale > 16.0f ? 16.0f : time_scale; }
  f32 time_of_day = 0.42f;      // 0..1 (0.25 sunrise, 0.5 noon, 0.75 sunset)
  f32 day_length = 0;           // seconds per full day while playing, 0 = frozen
  f32 sun_azimuth = 210;        // degrees, where the sun stands at noon
  f32 fog_density = 0.0009f;
  f32 exposure = 1;
  f32 ao_radius = 1.6f;
  f32 shadow_distance = 80;     // metres of the view the sun's shadow map covers (smaller: sharper)         // ambient occlusion reach in metres (scene scale), 0 = none
  bool clouds = true;
  Vec3 ground_color{0.19f, 0.27f, 0.15f};  // the endless ground plane under everything
  bool ground = true;
  // Contact physics (Box3D): the endless ground's material (two touching materials combine as
  // sqrt(a x b), Box3D's rule) and the contact softness - stiffness (Hz), damping ratio, push-out
  // speed cap (m/s), Box3D's world definition.
  f32 ground_friction = 0.7f, ground_restitution = 0;
  std::string ground_surface;  // "" or floor (physics::Surface)
  f32 contact_hertz = 30, contact_damping = 10, contact_speed = 3;
  f32 kill_z = -50;             // a player below this height respawns / loses
  std::string title;
  GameGoal goal = GameGoal::none;
  f32 time_limit = 0;           // seconds, 0 = none
  f32 score_target = 0;         // GameGoal::score
  u32 player = 0;               // the actor the player controls (0 = the first with a Player Controller)
  /// The template a joining player's pawn is a copy of (GameWorld::add_pawn; NetGame takes it for every player who
  /// joins). "": none - a level for one player.
  std::string pawn_template;
  bool observer = false;        // Play starts with a free camera: fly and watch, drag bodies (F8 takes over the player)
  // audio
  f32 master_volume = 1;
  std::string music;            // looping 2D track on the music bus ("" = none)
  f32 music_volume = 0.6f;
  std::string ambience;         // looping 2D bed on the ambience bus
  f32 ambience_volume = 0.6f;
  f32 reverb = 0.25f;           // master reverb amount 0..1
  f32 doppler = 1;              // Doppler scale for every 3D sound
};

struct TextureAsset {
  std::string id, name;
  std::shared_ptr<const std::string> src;  // data URL (png/jpeg/webp), shared by undo snapshots
  i32 width = 0, height = 0;
};

/// An imported audio file (wav, mp3, ogg, m4a/aac, flac - whatever the browser decodes).
struct SoundAsset {
  std::string id, name;
  std::shared_ptr<const std::string> src;  // data URL, shared by undo snapshots
  f32 duration = 0;             // seconds (informational)
};

/// One keyframe of a learned motion: the Micro Duck's 14 servo angles as its joints measure them.
struct MotionKey {
  f32 time = 0;                 // seconds from the start of the motion
  f32 joints[14] = {};          // relative to the home pose, radians, in the policy's joint order
  /// Where the body is at this keyframe, when it says so (`body`): `lift` metres (real size) above
  /// where the trunk is when the robot stands, `pitch` radians nose down. Posed in the Lehrer's
  /// weightless stage by lifting and tilting the robot; a keyframe without it leaves the body to the
  /// legs. This is how a jump is shown: crouched and low, then stretched and in the air.
  bool body = false;
  f32 lift = 0, pitch = 0;
};
constexpr f32 kMotionMinLift = -0.08f, kMotionMaxLift = 0.20f, kMotionMaxPitch = 1.2f;

/// A motion the Micro Duck learned in the Studio's Lehrer (docs/lehrer.md): the keyframes it was
/// taught from and the trained network. The level's walkers know it as a move of that name
/// (GameWorld::walker_skill, the Blueprint node Robot Move); one named like a move of the robot's
/// own (Kern's "jump") takes its place in this level. Without a network it is still to be taught.
struct MotionAsset {
  std::string name;             // the move's name (motion_name_ok)
  f32 duration = 1.2f;          // seconds, kMotionMinSeconds .. kMotionMaxSeconds
  std::vector<MotionKey> keys;  // in time order (none: taught from something else, as the jump is)
  std::shared_ptr<const std::string> onnx;  // the network (an ONNX file's bytes), shared by undo snapshots
};
// What the Lehrer takes as a keyframed motion (lehrer/motion.cpp).
constexpr f32 kMotionMinSeconds = 0.3f, kMotionMaxSeconds = 15.0f, kMotionMaxAngle = 2.5f;
constexpr std::size_t kMotionMaxKeys = 32;
/// What a motion may be called: a-z, 0-9, _ and -, 1 to 38 characters.
bool motion_name_ok(std::string_view name);

struct EditorCamera {
  Vec3 position{-24, -30, 18};
  f32 yaw = 51, pitch = -24;    // degrees
};

/// The actor Play possesses: world.player when it has a Player Controller, else the first that has one (never one of
/// a template).
struct Level;
u32 default_player(const Level& level);
/// The template an actor belongs to (itself or the template at the top of its parents), 0: none.
u32 template_of(const Level& level, u32 actor);

/// The names of a level's collision channels, in the order of their bits (WorldSettings::channels).
std::vector<std::string> channel_names(const WorldSettings& w);
/// The bits of the channels a text names ("World, Vehicle"); a name the level does not have is
/// no bit. "*" or "All": every bit.
u32 channel_bits(const WorldSettings& w, std::string_view names);

struct Level {
  std::string name = "Untitled";
  WorldSettings world;
  std::vector<Actor> actors;
  std::vector<TextureAsset> textures;
  std::vector<SoundAsset> sounds;
  std::vector<MotionAsset> motions;  // what the Lehrer taught the level's Micro Ducks
  logic::Graph logic;            // the level graph (Self = none; sees every actor's events)
  EditorCamera camera;
  ActorId next_id = 1;

  Actor* find(ActorId id);
  const Actor* find(ActorId id) const;
  Actor& add(Actor actor);       // assigns an id when actor.id == 0
  /// Children of `parent` in document order (0 = top level).
  std::vector<ActorId> children(ActorId parent) const;
  /// Matrix from actor space to world space (parents applied).
  Mat4 world_matrix(ActorId id) const;
  /// The nearest ancestor (or the actor itself) with a body, 0 = none.
  ActorId body_owner(ActorId id) const;
  bool is_ancestor(ActorId ancestor, ActorId id) const;
  const TextureAsset* texture(std::string_view id) const;
  const SoundAsset* sound(std::string_view id) const;
  const MotionAsset* motion(std::string_view name) const;
  MotionAsset* motion(std::string_view name);
};

// ---- serialization ----

json::Value to_json(const Level& level);
std::string to_text(const Level& level, i32 indent = 2);
/// Reads a level; unknown keys are ignored, missing ones take defaults.
bool from_json(const json::Value& doc, Level& out, std::string* error = nullptr);
bool from_text(std::string_view text, Level& out, std::string* error = nullptr);
json::Value actor_to_json(const Actor& a);
bool actor_from_json(const json::Value& v, Actor& out, std::string* error = nullptr);
json::Value world_to_json(const WorldSettings& w);
bool world_from_json(const json::Value& v, WorldSettings& out, std::string* error = nullptr);
/// Lays `keys` (an object with keys of a level's "world", as a device profile holds them: kern/app/project.h) on `w`.
/// False - `error` says which key and why - for a key WorldSettings does not have (the names it has are given) or a
/// value the level's reader does not take; `w` is then unchanged.
bool overlay_world(const json::Value& keys, WorldSettings& w, std::string* error = nullptr);

struct Issue {
  bool error = true;  // false: a warning, the level still plays
  ActorId actor = 0;
  std::string text;
};
/// Problems of a level: errors keep it from playing (dangling references, bad
/// values), warnings point at likely mistakes.
/// True for "", "none", "auto", a known "builtin:<name>" or an imported sound id.
bool sound_reference_ok(const Level& level, std::string_view ref);
std::vector<Issue> validate(const Level& level);

/// "#rrggbb" <-> sRGB 0..1.
std::string hex_color(Vec3 c);
bool parse_hex_color(std::string_view s, Vec3& out);
/// sRGB 0..1 -> linear.
Vec3 srgb_to_linear(Vec3 c);

}  // namespace kern::game
