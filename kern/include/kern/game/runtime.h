// The game runtime: presents a Level with the Kern renderer and plays it on
// Box3D. Kern Studio uses it for its viewports (editing, Simulate, Play) and
// exported games use it on its own.
//
//   GameWorld world(renderer, &night_windows);
//   world.sync(level);                       // meshes for the editor view
//   world.start(level, SimMode::play);       // Box3D world, controllers, rules
//   each frame: world.step(dt, input); world.update_camera(cam, dt, input); world.present(now_ms, eye);
//   world.stop();                            // back to the edited level
#pragma once

#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "kern/game/geometry.h"
#include "kern/game/level.h"
#include "kern/game/logic_nodes.h"
#include "kern/gfx/particles.h"
#include "kern/gfx/renderer.h"
#include "kern/physics/physics.h"

namespace kern { class Engine; }  // kern/app/app.h

namespace kern::game {
struct WeatherField;
struct Project;  // kern/game/project.h
struct WalkerPolicy;  // kern/game/walker_policy.h

/// Lit night windows on city buildings, driven by the buildings' wall records.
/// Register it with Renderer::init; GameWorld sets its night factor.
class NightWindows final : public ShaderExtension {
 public:
  f32 night = 0;
  const char* name() const override { return "kern-night-windows"; }
  Span<const ExtensionAttribute> attributes() const override;
  const char* vertex_declarations() const override;
  const char* vertex() const override;
  const char* fragment_declarations() const override;
  const char* fragment_surface() const override;
  void bind(const kern::Program& p) override;
  void frame_uniforms(UniformCache& cache, const Renderer&) override;

 private:
  u32 u_night_ = 0;
};

// ---- body planning (shared by the simulation and the editor's collision view) ----

struct ShapePlan {
  ActorId actor = 0;              // actor that contributed the collider
  physics::ShapeKind kind = physics::ShapeKind::box;
  Vec3 center;                    // in the body frame
  Quat rotation;
  Vec3 size{1, 1, 1};
  f32 radius = 0.5f, length = 1;
  std::vector<Vec3> points;       // hull / mesh vertices, body frame
  std::vector<u32> indices;       // mesh triangles
  ColliderComponent source;       // material, filter, sensor
  bool automatic = false;         // fitted to a mesh
};

struct BodyPlan {
  ActorId owner = 0;              // actor that owns the body (0 = the city / ground)
  Motion motion = Motion::fixed;
  bool implicit = false;          // created for a mesh, pickup or trigger without a body component
  Vec3 position;                  // body frame in world space (no scale)
  Quat rotation;
  std::vector<ShapePlan> shapes;
};

/// The bodies and compound shapes a level simulates with: actors with a body
/// component own one, children without a body are welded into the nearest
/// ancestor's body, and mesh/pickup/trigger actors outside any body get an
/// implicit one (static, or kinematic when they are animated).
std::vector<BodyPlan> plan_bodies(const Level& level);

// ---- play state ----

struct KERN_BLUEPRINT_TYPE PlayInput {
  f32 move_x = 0, move_y = 0, up = 0;  // -1..1 (right, forward, up)
  bool jump = false, boost = false;
  bool camera = false;                 // held: switches the vehicle view (chase / low interior) on press
  bool handbrake = false;              // vehicles: rear handbrake (drift)
  u32 robot = 0;                       // robot moves held (walker): 1 sit/stand, 2 pick, 4 kick left, 8 kick right, 16 roulade, 32 beak, 64 chirp, 128 wheee, 256 jump (Kern)
  f32 look_x = 0, look_y = 0;          // camera orbit in degrees since the last frame
  f32 turn_deg = 0;                    // heading change as it is (no sensitivity, no zoom): VR room turn, snap turn (CCW +)
  f32 speed_scale = 1;                 // soldier: the walk speed times this (VR arm-swing running: the arms' power; the gun stays usable)
  f32 zoom = 0;                        // camera distance change (wheel)
  // Remote players: the direction their camera looks (degrees) for camera-relative movement.
  f32 view_yaw = 0;
  bool has_view_yaw = false;
  f32 view_pitch = 0;                  // degrees, positive looks down (soldier aim)
  // soldier
  bool fire = false, aim = false, reload = false, crouch = false, interact = false;
  f32 look_stick_x = 0, look_stick_y = 0;  // gamepad right stick (-1..1), turned into look by the camera
  bool gamepad = false;                // the input came from a pad (aim assist, response curves)
  f32 rewind = 0;                      // server: seconds the shooter saw the world in the past (lag compensation)
};

/// replica: a network client's copy of a server's game (poses come from snapshots, see net_game.h).
enum class KERN_BLUEPRINT_TYPE SimMode : u8 { none, simulate, play, replica };
enum class KERN_BLUEPRINT_TYPE GameStatus : u8 { inactive, playing, won, lost };
const char* game_status_name(GameStatus s);

struct KERN_BLUEPRINT_TYPE Hud {
  GameStatus status = GameStatus::inactive;
  std::string title, message;
  f32 message_age = 0;            // seconds since the message appeared
  f32 score = 0;
  u32 pickups = 0, pickups_total = 0;
  f32 elapsed = 0, remaining = -1; // remaining < 0: no time limit
  f32 speed = 0;                  // m/s of the player
  f32 boost = -1;                 // 0..1, < 0: the controller has no boost
  bool boosting = false;          // the player's boost or lift thrusters fire
  bool interior = false;          // the low interior view is on
  f32 best = 0;                   // best finishing time of this session (0 = none)
  // soldier (first-person shooter) state of the local player
  bool soldier = false;
  f32 health = -1, max_health = 100, armor = 0;  // health < 0: no health
  i32 ammo = -1, magazine = 0, reserve = 0;      // ammo < 0: no weapon
  f32 reload = -1;                // 0..1 while reloading
  f32 spread = 0;                 // current spread in degrees (crosshair size)
  f32 hit_age = 99;               // seconds since our last hit (hit marker)
  bool hit_head = false, hit_kill = false;
  f32 damage_age = 99;            // seconds since we took damage (vignette)
  f32 damage_yaw = 0;             // direction the damage came from, relative to the view (degrees)
  f32 respawn_in = -1;            // seconds until respawn while dead
  bool aiming = false;
  f32 fov = 60;                   // current vertical field of view (degrees)
};

/// A hitscan shot for presentation (tracer, muzzle flash, impact).
struct SoldierArt;  // soldier_art.cpp
struct SoldierArtDelete { void operator()(SoldierArt* a) const; };

struct KERN_BLUEPRINT_TYPE ShotEvent {
  Vec3 from, to;
  ActorId shooter = 0, hit = 0;
  bool impact = false, head = false;
  Vec3 normal{0, 0, 1};           // surface normal at `to` (impacts)
  u8 surface = 0;                 // 0 nothing, 1 static world, 2 moving body, 3 flesh (no decal)
};

/// A sound the simulation asks for (GameAudio plays it). Cues are produced in
/// fixed steps and so are deterministic; the caller drains them every frame.
struct KERN_BLUEPRINT_TYPE SoundCue {
  std::string sound;              // "builtin:<name>" or an imported sound id
  Vec3 position;
  f32 volume = 1, pitch = 1;
  bool spatial = true;
  audio::Bus bus = audio::Bus::sfx;
  ActorId actor = 0;
  // The actor's voice (one at a time, like a robot's one speaker): `voice` cuts whatever it was
  // saying; `silence` only stops it.
  bool voice = false, silence = false;
};

/// What a network client needs to show its own soldier's HUD (sent by the server per client).
struct KERN_BLUEPRINT_TYPE SoldierState {
  f32 health = 100, max_health = 100, armor = 0;
  i32 ammo = 0, magazine = 0, reserve = 0;
  f32 reload = -1, spread = 0, respawn_in = -1;
  u8 hits = 0, damages = 0;        // counters: a change shows the hit marker / damage vignette
  bool hit_head = false, hit_kill = false, dead = false;
  f32 damage_yaw = 0;              // world yaw (degrees) the last damage came from
};

/// Network play: one fixed step of a player's input, numbered. The client sends them all and moves its
/// own player with them at once (client-side prediction); the server runs each exactly once, in order.
struct PawnCommand {
  u32 sequence = 0;
  PlayInput input;
};

/// Network play: where a player's movement stands after a command - what the server confirms and the
/// client predicts from (the same state and the same commands give the same steps). A walking player
/// (soldier, character) is its mover; a driven one (rolling, vehicle, hover car, flyer) its body. Then
/// everything its controller carries from step to step.
struct PawnMotion {
  u32 sequence = 0;                      // the last command it ran
  u32 queued = 0, starved = 0;           // its commands waiting on the server; steps since the last motion that had none
  bool walks = false;                    // a mover (else: a body)
  physics::CharacterMover::State mover;
  f32 height = 0;                        // the capsule's (it follows the crouch)
  physics::Pose pose;                    // a body: its pose and velocities
  Vec3 linear, angular;
  // the controller's state
  f32 crouch = 0, coyote = 0, jump_buffer = 0, clock = 0, facing = 0;
  f32 boost = 1, boost_hold = 0, lift_hold = 0, boost_pulse = 0, fall_speed = 0, flip = 0, flip_dir = 0;
  f32 tap_time = -10, tap_dir = 0, grip = 7.5f, steer_vis = 0, pitch_vis = 0, last_forward = 0;
  bool jump_latch = false, boost_latch = false, lifting = false, steer_released = true, airborne = false, was_boosting = false, faces = false;
};

struct KERN_BLUEPRINT_TYPE SimStats {
  u32 bodies = 0, awake = 0, shapes = 0, joints = 0, broken_joints = 0, contacts = 0;
  u64 steps = 0;
};

struct WalkerMove;  // a walker's one-shot move (runtime_internal.h)

/// What a program does in every fixed step of a world (kern/docs/project.md 6., GameWorld::set_fixed_step): the
/// program's C++, or the object of the engine of a program Blueprint that implements it (kern::Implements<kern::game::FixedStep>).
class FixedStep {
 public:
  virtual ~FixedStep() = default;
  /// One fixed step of `dt` seconds. The world calls it after the physics step and the step's events (contacts,
  /// triggers, health), right before the Blueprints' Event Tick of the same step - so what it changes, every Blueprint
  /// of the world sees in that tick, and forces it applies act in the next physics step.
  virtual void fixed_step(f64 dt) = 0;
};

class InterpretedJobs;   // (kern/game/interpreted_jobs.h: the jobs of a world's Blueprints the interpreter runs)

class GameWorld {
 public:
  explicit GameWorld(Renderer& renderer, NightWindows* windows = nullptr);
  /// A world of the program the engine runs: the engine's renderer, and the engine's project (Engine::project) as its
  /// own - how a program makes its worlds (kern/docs/project.md 3.); it starts the project's levels by their paths
  /// (start_level) without handing the project on.
  explicit GameWorld(Engine& engine);
  ~GameWorld();
  GameWorld(const GameWorld&) = delete;
  GameWorld& operator=(const GameWorld&) = delete;

  /// Renderer layer bits for the scene meshes (default 1).
  void set_layers(u32 layers);

  // ---- presentation ----
  /// Brings the renderer's meshes in line with `level` (only what changed is
  /// re-uploaded). Ignored while a simulation runs.
  void sync(const Level& level);
  void clear();
  /// The actor a renderer mesh belongs to (0 = none, e.g. the ground).
  ActorId actor_for_mesh(u32 mesh) const;
  /// Current world matrix of an actor (simulated pose while running).
  bool actor_matrix(ActorId id, Mat4& out) const;
  /// World bounds of an actor's meshes at the current pose.
  bool actor_bounds(ActorId id, Aabb& out) const;
  /// Renderer meshes of an actor (selection outline).
  void actor_meshes(ActorId id, std::vector<u32>& out) const;
  /// Texture assets that need pixels from the host (decoded images).
  std::vector<std::string> pending_textures() const;
  bool set_texture_pixels(const std::string& id, i32 width, i32 height, const u8* rgba);
  /// Lighting, sky, fog and point lights for the frame; returns the night factor.
  f32 apply_lighting(Vec3 eye);
  /// Time of day used for lighting (advances while simulating).
  f32 time_of_day() const { return time_of_day_; }
  /// Uploads the frame's poses, particles and city traffic.
  void present(f64 now_ms, Vec3 eye);

  // ---- simulation ----
  /// Builds the Box3D world from `level` and starts Simulate or Play. With a project (set_project), a name that
  /// stands in the level and in the project (library_conflicts) keeps it from starting; with a device profile too
  /// (set_profile), its world settings lie on the level's (the level's, then the profile's keys).
  bool start(const Level& level, SimMode mode);
  /// Starts the level of its project at `path` (as the project's "levels" name it: Project::level_text) - how a
  /// program starts a world and changes to the next one (stop, then start_level of the next; what the program keeps -
  /// points, a state - is its own and stays). False, with the reason: the world has no project (set_project), the
  /// project has no level of that path (its levels named) or not its text, the text is no level (where and why).
  bool start_level(std::string_view path, SimMode mode);
  /// The project the level belongs to (kern/game/project.h; null: none): its Blueprints' libraries are found in the
  /// level first, then in the project. It must outlive the world's runs.
  void set_project(const Project* project) { project_ = project; }
  /// The program's fixed step (FixedStep: where in a step it runs); one, null: none. It must outlive the world's runs
  /// or be taken back (set_fixed_step(nullptr)) before it ends.
  void set_fixed_step(FixedStep* step) { fixed_step_ = step; }
  FixedStep* fixed_step_handler() const { return fixed_step_; }
  const Project* project() const { return project_; }
  /// The project's device profile this world runs on (kern/app/project.h DeviceProfile; "": none): a start (start,
  /// start_level) lays its world settings on the level's - the level's first, then the profile's keys. A world of the
  /// program has the launch argument profile=<name> (GameWorld(Engine&)); a host without a program sets it here. A name
  /// the project has no profile of keeps the world from starting (the names it has are said).
  void set_profile(std::string name) { profile_ = std::move(name); }
  const std::string& profile() const { return profile_; }
  void stop();
  bool running() const { return mode_ != SimMode::none; }
  /// Counts start() calls (restart included): listeners notice a fresh run.
  u32 session() const { return session_; }
  SimMode mode() const { return mode_; }
  void set_paused(bool paused) { paused_ = paused; }
  bool paused() const { return paused_; }
  /// Switches between Simulate and Play while running (Play needs a player).
  bool set_mode(SimMode mode);
  /// Advances real time `dt` (fixed steps at the level's rate, at most 8 per call).
  void step(f32 dt, const PlayInput& input);
  /// Exactly one fixed step (also while paused).
  void step_once(const PlayInput& input = {});
  bool restart();
  /// Moves `camera` like the player's camera; false without a possessed player.
  bool update_camera(Camera& camera, f32 dt, const PlayInput& input);
  ActorId player() const { return player_; }
  f32 camera_yaw() const { return camera_yaw_; }
  bool interior_view() const { return interior_view_; }
  f32 camera_pitch() const { return camera_pitch_; }
  f32 sim_time() const { return sim_time_; }
  /// How often the world steps per second: the level's WorldSettings::step_hz as the world runs it (15 to 480) - what a
  /// program whose own fixed step goes along with the world's asks (WorldSettings is no type of the Blueprints; this is
  /// its node, "GameWorld step hz").
  f32 step_hz() const { return clamp(level_.world.step_hz, 15.0f, 480.0f); }

  // ---- players (multiplayer) ----
  /// Adds a player's pawn: a copy of the level's template `template_name` (it has a player controller) made as spawn
  /// makes one - the one way of copying (kern/docs/runtime_actors.md) -, placed next to the level's player start.
  /// `id` forces the root's id (a network client mirrors its server); children follow with consecutive ids. The
  /// level's own player (world.player) is an actor of the level, never a copy. Returns the pawn's root actor (0, with
  /// the reason: the world does not run, no such template, it has no controller, the ids are taken).
  ActorId add_pawn(std::string_view template_name, ActorId id = 0);
  bool remove_pawn(ActorId pawn);
  /// The template a pawn was copied from (the pawn itself for the level's own player).
  ActorId pawn_source(ActorId pawn) const;
  /// Input of a remote player's pawn (used in the next fixed steps).
  void set_pawn_input(ActorId pawn, const PlayInput& input);
  /// Server: a remote player's numbered commands (any order, repeats ignored). Its pawn runs each
  /// exactly once, in order, one per fixed step. A walking player (soldier, character) runs more at once
  /// only with the steps it waited (at most a quarter second): never faster than the clock. A driven
  /// one (rolling, vehicle, hover car, flyer: one physics step each) runs its last one again when none
  /// is there (PawnMotion::starved: its client then runs a little ahead). A lost command is the one
  /// before it again. A walker takes the newest as its input (with a press of any of them).
  void queue_pawn_commands(ActorId pawn, const std::vector<PawnCommand>& commands);
  /// Server: a player's movement after the last command it ran. False: it runs no commands.
  bool pawn_motion(ActorId pawn, PawnMotion& out);
  /// Client: whether this machine's player can be moved here at once (every controller but the walker).
  bool predicts_local() const;
  /// Client: runs one command of this machine's player at once (prediction) - for a driven one with a
  /// physics step of its body -, its sounds and camera feel with `effects`. False: it cannot be.
  bool predict_local(const PlayInput& command, f32 dt, bool effects);
  /// Client: this machine's player's movement, and setting it (the server's, to run the commands it
  /// has not confirmed yet again from there).
  bool local_motion(PawnMotion& out) const;
  bool set_local_motion(const PawnMotion& motion);
  /// Client: this machine's player's pose after its last predicted step, and how it is shown.
  bool local_pose(physics::Pose& out) const;
  void present_local(const physics::Pose& pose);
  /// Client: a sound the server sent that this machine already played for its own player.
  bool predicted_cue(const SoundCue& cue) const;
  /// The pawn this machine controls and the camera follows.
  void set_local_pawn(ActorId pawn);
  std::vector<ActorId> pawns() const;
  /// Collected pickups / used triggers since the last call (appended as id, alive).
  void take_alive_changes(std::vector<std::pair<ActorId, bool>>& out);
  std::vector<ActorId> dead_actors() const;
  void set_alive(ActorId id, bool alive);
  /// Actors whose pose changes while running (dynamic and kinematic bodies).
  void networked_actors(std::vector<ActorId>& out) const;
  KERN_PLACE Hud& hud_mut() { return hud_; }

  // ---- replica (network client) ----
  /// Starts `level` as a replica: bodies only follow the poses set here, rules run on the server.
  bool start_replica(const Level& level);
  void set_replica_pose(ActorId id, Vec3 position, Quat rotation);
  /// Advances the replica's clock (`time` = the server time being shown).
  void step_replica(f32 dt, f32 time, const PlayInput& input);
  const Hud& hud() const { return hud_; }
  /// The local soldier's aim-down-sights blend (0 hip .. 1 at the sights; a scope is on above .85).
  f32 aim_blend() const { return aim_blend_; }
  SimStats stats() const;
  const Level& level() const { return level_; }  // the level being presented or simulated
  physics::World& physics() { return physics_; }
  /// The Box3D body that moves an actor (its own, an ancestor's or its implicit one).
  physics::Body actor_body(ActorId actor) const;

  /// Drags a dynamic body (Simulate): true when the actor under `point` can be grabbed.
  bool begin_grab(ActorId actor, Vec3 point);
  void move_grab(Vec3 target);
  void end_grab();
  bool grabbing() const { return grab_.active() || pose_drag_ != 0; }

  /// Physics debug geometry as a line list (positions xyz, colours rgb per vertex).
  void debug_lines(bool colliders, bool contacts, bool joints, std::vector<f32>& positions, std::vector<f32>& colors) const;
  /// Messages of the last steps (pickups, joints breaking, ...); cleared by the caller.
  KERN_PLACE std::vector<std::string>& events() { return events_; }
  /// Sounds of the last steps (jumps, pickups, impacts, ...); cleared by the caller.
  KERN_PLACE std::vector<SoundCue>& sound_cues() { return cues_; }
  /// Shots of the last steps (soldiers); presented and then cleared by present().
  KERN_PLACE std::vector<ShotEvent>& shots() { return shots_; }
  /// Applies damage (server / standalone): armor first, death, respawn, score for `attacker`.
  void damage(ActorId target, f32 amount, ActorId attacker, bool head, Vec3 from);
  /// Health of an actor (-1 = no health). Network replicas set what the server sends.
  f32 health_of(ActorId id) const;
  void set_health(ActorId id, f32 health, f32 armor, bool dead);
  /// Server: HUD state of a soldier pawn for its client. False if the pawn is no soldier.
  bool soldier_state(ActorId pawn, SoldierState& out) const;
  /// A dead soldier comes back at the next step (a game whose player respawns on input sets a long
  /// respawnDelay and calls this). False when it is not dead.
  bool respawn_now(ActorId pawn);
  /// Client: applies the server's state of this machine's soldier to the HUD.
  void apply_soldier_state(const SoldierState& s);
  /// The camera the frame is drawn with (view model of a first-person player).
  void set_view(const Camera& camera) { view_camera_ = camera; view_valid_ = true; }
  /// VR: the first-person weapon in the hand - `hand` (x right, y up, z back, the controller's
  /// pointing ray along -z) places the gun's grip there; nullptr: back in front of the camera.
  void set_view_hand(const Mat4* hand) { view_hand_valid_ = hand != nullptr; if (hand) view_hand_ = *hand; }
  /// False for collected pickups and used triggers (and their children).
  bool actor_alive(ActorId id) const;
  const PlayInput& last_input() const { return last_input_; }

  // ---- logic (Kern Logic graphs: the level's and the actors') ----
  /// The running graphs (Play and Simulate on the authority; null otherwise).
  logic::Runtime* logic_runtime() { return logic_.get(); }
  /// The world of this world's actors and its objects of the engine (0: it never ran): what an Actor of it says (logic::ActorHandle::world, kern/docs/project.md 7). Every start makes a new one - an actor of
  /// the level before names nothing in the next.
  logic::WorldId world_id() const;
  /// The actor of this name as an Actor of this world (logic::ActorHandle: its id and world_id) - what a program holds
  /// of a world's actor to reach its Blueprint (kern/docs/project.md 7: Call on Actor, Get Variable on Actor, Call Event
  /// from a program Blueprint). Actor{} with the reason (last_error): the world does not run, it has no actor of that
  /// name. (find_actor gives the id within the world.)
  logic::ActorHandle actor_named(std::string_view name) const;
  /// A Blueprint whose C++ class the program has runs as that class (logic::Runtime::native).
  /// Off: the interpreter or the JIT, whatever the program has - read when the game starts.
  bool logic_native = true;
  /// A key of this machine's keyboard while playing ("KeyF", "Digit1"...): On Key events.
  void key_event(const std::string& code, bool down);
  /// Replicated changes made by logic (the network server sends them; clients apply them).
  struct PropertyChange { ActorId actor = 0; std::string path; json::Value value; };
  /// A copy of a template (spawn): the template's name, the root's id and where it stands.
  struct KERN_BLUEPRINT_TYPE SpawnChange { std::string template_name; ActorId id = 0; Transform at; };
  void take_replicated_changes(std::vector<PropertyChange>& props, std::vector<SpawnChange>& spawns);
  /// Everything changed so far (for players who join later).
  void replicated_state(std::vector<PropertyChange>& props, std::vector<SpawnChange>& spawns) const;
  /// Sets a component property of a running actor by its path in the level file ("components.light.intensity") - the
  /// way changes are replicated. False with the reason (last_error): no such actor, an empty or a locked path (id,
  /// parent, components.logic), a path the actor does not have (the keys where it stops are named), a value of another
  /// kind than the field's (a number for a number - a text only when it is all a number -, true/false for a flag, a
  /// number for a vector sets all three, a #rrggbb text for a colour).
  bool set_property(ActorId id, const std::string& path, const json::Value& value);
  /// The colour of the actor's mesh material (0..1 a channel; stored as in the level, 8 bits a channel). False with the
  /// reason: no such actor, it has no mesh.
  bool set_material_color(ActorId id, Vec3 color);
  /// The same with a number, a truth value or a text as the value - the JSON value it is (what a
  /// Blueprint has to give: it holds no JSON).
  bool set_property_number(ActorId id, const std::string& path, f64 value);
  bool set_property_flag(ActorId id, const std::string& path, bool value);
  bool set_property_text(ActorId id, const std::string& path, const std::string& value);
  /// A copy of the level's template `template_name` (an actor with "template": true) with its children, components
  /// and Blueprint, its root at `at` in the world (scale too) - kern/docs/runtime_actors.md. The ids are the next free
  /// ones (root, then its children as in the level): the same calls give the same ids. `id` forces the root's id (a
  /// replica mirrors its server). 0 with the reason (last_error): the world does not run, no template of that name
  /// (the level's templates are named), the ids are taken.
  logic::ActorHandle spawn(std::string_view template_name, const Transform& at, ActorId id = 0);
  /// The level's templates and their children while the world runs (they are not in level()).
  const Level& templates() const { return templates_; }
  bool teleport(ActorId id, Vec3 position, const Vec3* rotation_deg = nullptr);
  Vec3 actor_velocity(ActorId id) const;
  bool set_actor_velocity(ActorId id, Vec3 velocity);
  bool push_actor(ActorId id, Vec3 amount, bool impulse);  // impulse (N*s) or force for one step (N)
  bool set_simulate_physics(ActorId id, bool simulate);
  bool set_joint_motor(ActorId id, i32 joint, bool enable, f32 speed, f32 max_force);
  ActorId find_actor(std::string_view name) const;
  void actors_with_tag(std::string_view tag, std::vector<ActorId>& out) const;
  bool has_tag(ActorId id, std::string_view tag) const;
  /// Closest hit between two points (sensors ignored): actor, point, normal.
  /// `filter`: what the ray meets (Box3D's query filter: the channels it accepts and its own).
  bool line_trace(Vec3 from, Vec3 to, ActorId ignore, ActorId& actor, Vec3& point, Vec3& normal, physics::QueryFilter filter = {});
  void add_score(f32 points);
  void end_game(bool won, const std::string& message);
  void show_message(const std::string& message) { say(message); }
  void play_sound(const std::string& sound, Vec3 at, f32 volume, f32 pitch, bool spatial, ActorId actor = 0) { cue(sound, at, volume, pitch, spatial, spatial ? audio::Bus::sfx : audio::Bus::ui, actor); }
  void particle_burst(Vec3 at, Vec3 color) { burst(at, color); }
  void shake_camera(f32 amount) { shake_ = max_of(shake_, amount); shake_energy_ = min_of(1.35f, shake_energy_ + amount); }
  /// Points the first-person weapon's sights at a world point (a touch shot / a dragged fire finger,
  /// SpawnCity's first_person_controller: grip fixed, rotation only) for `hold_s` seconds; then it
  /// returns to the crosshair. `snap`: on the target at once (a new shot leaves the aligned muzzle).
  void aim_view_model(Vec3 world_point, f32 hold_s, bool snap) {
    view_aim_point_ = world_point;
    view_aim_hold_s_ = hold_s;
    view_aim_set_ = true;
    view_aim_snap_ = view_aim_snap_ || snap;
  }
  void destroy_actor(ActorId id);
  void heal(ActorId id, f32 amount);
  void give_ammo(ActorId pawn, i32 rounds);
  /// Calls a logic Custom Event by name (Studio console, other systems).
  void call_logic_event(const std::string& name, ActorId target = 0);

  // ---- walkers (articulated robots on their policies; src/game/walker.cpp) ----
  /// What a walker's sensors report, like the real Micro Duck's: the head ToF (VL53L8CX, 8 x 8
  /// zones over 45 x 45 degrees) classified as the robot does (kinematics/src/tof.rs), the trunk IMU.
  struct KERN_BLUEPRINT_TYPE WalkerSensors {
    static constexpr int kZones = 64;
    f32 range[kZones] = {};           // slant range per zone, metres in the robot's own scale; < 0 = no return
    u8 zone[kZones] = {};             // 0 empty, 1 too close, 2 floor, 3 obstacle
    f32 nearest = -1;                 // closest obstacle, horizontal metres (robot scale), < 0 = none
    f32 nearest_bearing = 0;          // its direction relative to the trunk heading, radians (+ = left)
    f32 free_left = 0, free_right = 0;  // how open the left / right halves are (0 blocked .. 1 free)
    Vec3 gravity{0, 0, -1};           // trunk frame
    bool fallen = false;
    f32 speed = 0;                    // horizontal, robot scale m/s
    f64 tof_time = -1;                // simulation time of the last ToF frame
    // The last frame's returns for the obstacle model (autod obstacle.rs): world x, y (robot scale)
    // and height above the floor (z), within 1.5 m (real) and 0.35 m high; and how many beams
    // within 0.3 rad of straight ahead said something (a return, the floor, or nothing in range).
    i32 hits = 0;
    Vec3 hit[kZones];
    i32 forward_observed = 0;
  };
  /// The walker `id` (0 = the first one): its sensors; false when there is no such walker.
  bool walker_sensors(ActorId id, WalkerSensors& out) const;
  /// The head camera of walker `id` (0 = the first): the robot's IMX219, 62 degrees wide, 16:9.
  bool walker_camera(ActorId id, Camera& out) const;
  /// Commands for walker `id` (0 = all): twist in the robot's real units (m/s, rad/s), head deltas
  /// (radians). They override autonomy for `hold` seconds (0 = until the next command).
  bool walker_command(ActorId id, f32 forward, f32 strafe, f32 turn, f32 hold);
  bool walker_look(ActorId id, f32 yaw, f32 pitch, f32 hold, f32 neck = 0);  // neck: neck pitch (rad), as the head command's first slot
  /// Autonomy on / off (on: it roams on its own whenever nobody drives it).
  bool walker_set_autonomous(ActorId id, bool on);
  /// Autonomous soccer on / off (robotd's robot.soccer {autonomous}, Pollen's soccer.rs): the duck
  /// looks for a ball, walks to it, lines a foot up and kicks it, again and again; the brain stands
  /// aside meanwhile. The autonomous brain switches it on by itself in its BallPlay.
  bool walker_soccer(ActorId id, bool on);
  bool walker_quack(ActorId id);
  /// One of the robot's moves, as its daemon schedules them (robotd control.rs): "sit" (toggles
  /// sit / stand), "pick" (ground pick; the crouch on rollers), "kick_left", "kick_right",
  /// "roulade" (asked again while it runs, it rolls on), Kern's "jump" - or a motion the level
  /// taught it (Level::motions), by its name; one named like a move of the robot's own runs in its
  /// place. Returns "" when it started, else why not.
  std::string walker_skill(ActorId id, std::string_view skill);
  /// Opens (1) or closes (0) the beak.
  bool walker_mouth(ActorId id, f32 open);
  /// Whether walker `id` holds something in its beak: told to shut, the mouth servo's encoder reads
  /// it open by more than 2 degrees.
  bool walker_holding(ActorId id) const;
  /// A hand on walker `id` for `seconds` (its brain's Petted state; the robot senses it, Kern has
  /// no touch sensor). 0 lifts it.
  bool walker_pet(ActorId id, f32 seconds);
  /// Walker `id` hears something: a voice (it answers) or a noise (it stirs from a doze).
  bool walker_hear(ActorId id, bool voice);
  /// How hard walker `id`'s servos work (each control tick): strain = mean torque as a share of the
  /// stall torque (0 idle .. 1 stalled), drive = sum of share x speed (rad/s real, the mechanical
  /// work), speed = sum of joint speeds (rad/s real). Its servo sound follows these.
  bool walker_servo_load(ActorId id, f32& strain, f32& drive, f32& speed) const;
  /// The network driving the robot now: "walk", "stand", "sit", "rise", "ground_pick", a skill.
  std::string walker_driving(ActorId id) const;
  /// ... and its file (WalkerPolicy::file: "velocity_hd1910.onnx"); "" when none drives it.
  std::string walker_network_file(ActorId id) const;

  // ---- Training (kern/src/lehrer): a learning policy drives the walkers ----------------------------
  /// External control: walker `id`'s controller takes the action set with set_walker_action in place
  /// of its networks (when no skill, pick or sit runs). The servos take it as trained: home + action,
  /// scale 1, no low-pass, through the actuator delay.
  bool set_walker_external(ActorId id, bool on);
  /// The walker's policy is fed as Pollen's scripts/infer_policy.py feeds it: the command as it is
  /// given and the joint speeds of this tick; with gear play (JointComponent::play) the servos and the
  /// policy read the motor's side of the play; the gyro and the trunk's attitude are those of the
  /// state the last physics step started with (the script reads MuJoCo's sensor data and xquat, which
  /// a step computes before it moves the bodies: one physics step older than the joints' angles).
  /// (Otherwise as on the robot and in training: the command smoothed, the joint speeds one control
  /// tick old, the encoders at the links, gyro and attitude as they are.) For the reference
  /// comparison.
  bool set_walker_script_timing(ActorId id, bool on);
  /// The network the walker walks, turns and stands with in place of its gait's (velstand): one the
  /// Lehrer trained on the velocity task, tried on the duck. Then the network alone has the robot, as
  /// in training: no daemon (fall, park, pick-up watch, idle look-around), no moves on the keys.
  /// Null: its gait's again.
  bool set_walker_gait(ActorId id, std::shared_ptr<const WalkerPolicy> net);
  /// Keyframe posing (in a level without gravity): the trunk is pinned and every joint holds the
  /// angle it has; a link taken with the mouse joint (begin_grab) swings free within its hinges'
  /// limits and holds where it is let go.
  bool set_walker_pose_edit(ActorId id, bool on);
  /// While posing: the servos take walker `id` to `joints` (relative to home, rad) by their own law,
  /// a keyframe shown as the robot reaches it. The next grab holds the measured angles again.
  bool set_walker_pose(ActorId id, const f32 joints[14]);
  /// While posing: the whole robot, as it is posed, lifted `lift` metres (real size) above where
  /// posing began and pitched `pitch` radians nose down - a hand under the weightless robot. For a
  /// keyframe's body (MotionKey::lift, pitch): crouched low, stretched in the air. The robot floats
  /// there over the next steps (15 cm/s of its size), its limbs coming along on their joints.
  bool set_walker_pose_body(ActorId id, f32 lift, f32 pitch);
  /// Where set_walker_pose_body (or a hand on the trunk: begin_grab while posing) takes walker `id`.
  bool walker_pose_body(ActorId id, f32& lift, f32& pitch) const;
  bool set_walker_action(ActorId id, const f32 action[14]);
  /// Zeros that are off (rad, 14 joints): a joint told to go to an angle goes to that angle less its error, as a servo
  /// does that measures against its own zero (mjlab JointPositionAction: target = action - encoder_bias). The other half,
  /// that it also reads that much more, is whoever feeds the observation's (lehrer::DuckEnv).
  bool set_walker_encoder_bias(ActorId id, const f32 bias[14]);
  /// The servos' goals as given, in place of a controller: walker `id`'s servos take `target` (absolute,
  /// rad - what WalkerOutput::target holds) at each control tick, through their delay; no network runs
  /// and nothing of the robot's daemon. `gain`: the firmware's P as a share of the running one (1 the
  /// policy's; the daemon softens it while the robot falls and while it is posed). For a body that is
  /// to do what another one was told (the twin's ghost: the real robot's commands on the simulated
  /// one). Null: its controller again.
  bool set_walker_targets(ActorId id, const f32* target, f32 gain = 1);
  /// Where a walker is and how it moves: what set_walker_body puts it into, in WalkerProbe's units.
  struct WalkerBody {
    Vec3 position;                    // trunk origin, real metres
    Quat rotation;                    // trunk -> world
    Vec3 velocity, spin;              // of the trunk's origin, world frame, real m/s and rad/s
    f32 joint[14] = {}, joint_speed[14] = {};  // relative to home (rad), real rad/s
  };
  /// The walker as it is now (WalkerProbe's numbers, the encoders at the links).
  bool walker_body(ActorId id, WalkerBody& out) const;
  /// Puts walker `id` into `body`: every link where the joints' angles have it, moving as their speeds
  /// and the trunk's say, the servos' rotors with them. What its servos were told stays (the commands on
  /// their way, the motors' state): the body is another one, not the past. False for values that are
  /// not finite.
  bool set_walker_body(ActorId id, const WalkerBody& body);
  /// What a Micro Duck in `body` rests on: the lowest point of everything of it that touches a floor
  /// (its soles, housings and printed parts as add_micro_duck gives them), by attitude and joints
  /// alone. `at`: the point relative to the trunk's origin, world axes, real metres; `velocity`: how
  /// it moves relative to the trunk's origin (real m/s; the trunk's spin and the joints' speeds carry
  /// it). `point` names it, for asking where the same point is a tick later (`point` >= 0: that point
  /// in place of the lowest). A robot that knows no more than its IMU and its encoders is where its
  /// resting point was plus how the point moved under it.
  struct WalkerSupport {
    i32 point = -1;
    Vec3 at, velocity;
  };
  static bool walker_support(const WalkerBody& body, WalkerSupport& out, i32 point = -1);
  /// A Micro Duck that is only shown - actors `trunk` .. `trunk` + 15 as add_micro_duck lays them out,
  /// their bodies kinematic, no joints - set into `body`: the real robot's figure beside its simulation.
  bool set_walker_figure(ActorId trunk, const WalkerBody& body);
  /// Training: how many physics steps late the command reaches walker `id`'s servos in the next step
  /// (0 .. its servo_delay in steps, which is how long its history is). Pollen's training draws the bus
  /// delay anew in every physics step (mjlab's DelayBuffer with its update period 0: "each step, a lag
  /// is sampled uniformly"), and a lag reaches no further back than the commands sent since the start,
  /// as that buffer has it. Negative: the walker's own constant servo_delay again.
  bool set_walker_lag(ActorId id, i32 steps);
  /// The observation walker `id`'s controller builds at its next control tick (robotd's 61, the
  /// command slots 48..60 as last smoothed); no side effects. Exact between ticks: the world is at a
  /// tick when walker_tick_due says so.
  bool walker_observation(ActorId id, f32 observation[61]) const;
  /// True when the next fixed step starts a control tick of walker `id`.
  bool walker_tick_due(ActorId id) const;
  /// The real robot (kern_robotd, docs/roboter.md): what its IMU board and its encoders measure, in
  /// the robot's real units - the trunk's attitude (trunk to world), the gyro (trunk frame, rad/s), the
  /// 14 joints (absolute, rad) and their speeds (rad/s). While a feed is set, walker `id`'s controller -
  /// robotd's: the networks, the pick-up watch, the answer to a fall, the moves, sitting - reads it in
  /// place of the simulated body; walker_output says what it commands the servos.
  struct WalkerFeed {
    Quat attitude;
    Vec3 gyro;
    f32 joint[14] = {}, joint_speed[14] = {};
  };
  bool set_walker_feed(ActorId id, const WalkerFeed& feed);
  bool clear_walker_feed(ActorId id);
  /// A world that only controls (kern_robotd): each fixed step runs the controllers and the rest of the
  /// step, but moves no body - no servo torques, no physics step. For a world whose walkers are all fed:
  /// a fed controller reads the real robot, not its body here, so it commands the same as in a world that
  /// moves (test micro_duck_controller_fed_in_a_world_that_only_controls_commands_the_same) - without
  /// the solver's cost, nine tenths of a tick on the real duck's computer.
  void set_controllers_only(bool on) { controllers_only_ = on; }
  /// What walker `id`'s controller commanded at its last control tick: the 14 servo targets
  /// (absolute, rad), the firmware gain (robotd's XL330 scale: 0 the policy's own, 50 limp, 160
  /// posing), the mouth's target (rad) and who drives ("walk", "stand", "limp_fall", "held", a move).
  struct WalkerOutput {
    f32 target[14] = {};
    f32 gain = 0, mouth = 0;
    std::string driving;
    bool network = false;   // a network gave the targets this tick (not: limp, posed, held, parked)
    bool parked = false;    // its attempts to get up are used up: stiff at home until it stands on its feet
  };
  bool walker_output(ActorId id, WalkerOutput& out) const;
  /// The observation its controller used at the last tick (after the command slots were written).
  bool walker_last_observation(ActorId id, f32 observation[61]) const;
  /// What a Lehrer's reward and its critic read, in real units (the robot's size and time, not the
  /// world's kWalkerScale): the trunk's pose and velocity, the soles on the ground, a link on a link.
  struct KERN_BLUEPRINT_TYPE WalkerProbe {
    Vec3 position;                  // trunk origin, real metres (world position / scale)
    Quat rotation;
    Vec3 velocity, spin;            // world frame, real m/s and rad/s
    Vec3 gravity;                   // projected gravity in the trunk frame (what the IMU gives)
    bool foot_contact[2] = {};      // left, right sole on something that is not the duck
    f32 foot_height[2] = {};        // left, right ankle link origin above the floor, real metres
    bool self_contact = false;      // two of its own parts touch
    bool part_contact = false;      // its printed parts or soles touch each other (the self-collision hulls: Kern's own, not in Pollen's rewards)
    bool body_contact = false;      // a part other than the soles touches something not the duck
    f32 joint[14] = {}, joint_speed[14] = {};  // relative to home (rad), real rad/s
    f32 action[14] = {};            // the last action
    Vec3 beak;                      // the beak's tip (the model's site mouth_tip), real metres, world frame
    f32 play[14] = {};              // each servo joint's gear play now (rad; 0 without play)
    // Each servo in the last step (real N*m and rad/s; zero without a motor model): what its
    // gearbox friction was reckoned from (the motor's and the load's torque of the step before, the
    // joint's speed), the friction it may give (the budget) and gave, and the motor's torque.
    f32 servo_motor_before[14] = {}, servo_load[14] = {}, servo_speed[14] = {};
    f32 servo_friction[14] = {}, servo_friction_given[14] = {}, servo_motor[14] = {};
  };
  bool walker_probe(ActorId id, WalkerProbe& out) const;
  /// What Pollen's velocity recipe measures beyond the probe (mjlab's sensors on the robot), in real
  /// units and the world frame unless named otherwise: the trunk's own frame (its MJCF body frame,
  /// trunk_base: velocities of its origin, not of its centre of mass), the feet at their sites
  /// left_foot / right_foot (position, velocity, clearance above the floor as the foot_height_scan
  /// gives it on flat ground), each sole's contact with something not the duck and its net force,
  /// and the whole robot's angular momentum about its centre of mass (subtreeangmom of trunk_base).
  struct KERN_BLUEPRINT_TYPE WalkerMotion {
    Vec3 root_velocity, root_spin;  // the trunk's origin, in the trunk's frame (root_link_*_vel_b)
    Vec3 foot_position[2], foot_velocity[2];
    f32 foot_clearance[2] = {};
    bool foot_contact[2] = {};
    Vec3 foot_force[2];             // N, the floor (or what it stands on) on the sole
    Vec3 angular_momentum;          // kg*m^2/s
    i32 self_contacts = 0;          // pairs of its own parts that touch (the self_collision sensor's found)
  };
  bool walker_motion(ActorId id, WalkerMotion& out) const;
  /// What the floor pushes on walker `id`'s parts, as the velstand recipe's contact sensors read it
  /// (mjlab ContactSensor, reduce "netforce", secondary the terrain): the summed force of the contacts
  /// with anything not the robot, real newtons, world frame - on its XL330 housings together
  /// (servo_ground_contact), on its head's links (head_ground_contact: Pollen's HEAD_BODY_NAMES - neck,
  /// neck_pitch, yaw_roll_motion, jaw_soft with the beak's lower half, and bearing_roll, the right hip's
  /// yaw link of that name), on its trunk (trunk_ground_contact).
  struct KERN_BLUEPRINT_TYPE WalkerGroundForces { Vec3 housings, head, trunk; };
  bool walker_ground_forces(ActorId id, WalkerGroundForces& out) const;
  /// A shove: adds `velocity` (real m/s, world frame) to every part of walker `id` (training's
  /// push_by_setting_velocity on the whole robot).
  bool walker_push(ActorId id, Vec3 velocity);
  /// The last call its voice made ("greet", "chirp", "wheee", ...), "" before the first.
  std::string walker_said(ActorId id) const;
  /// Its servo joints now (radians, the MJCF angle) with their ranges: the policy's 14, the mouth.
  struct KERN_BLUEPRINT_TYPE WalkerJoint { std::string name; f32 angle = 0, lower = 0, upper = 0; };
  std::vector<WalkerJoint> walker_joints(ActorId id) const;
  // ---- Kern's play layer (walker_play.cpp): ball and sock, a learned network (docs/lehrer.md) ------
  static constexpr i32 kPlayObs = 23, kPlayActions = 9;
  static constexpr i32 kPlayDecisionTicks = 2;  // control ticks per play decision (25 Hz)
  /// What the play network of walker `id` sees now (side-effect free; exact between ticks).
  bool walker_play_observation(ActorId id, f32 out[kPlayObs]) const;
  /// The Lehrer drives the play layer: at each decision its action replaces play.onnx's, and the
  /// layer is always engaged.
  bool set_walker_play_external(ActorId id, bool on);
  bool set_walker_play_action(ActorId id, const f32 action[kPlayActions]);
  /// The camera's detector as a device model: position noise (sd = abs + rel x distance, real
  /// metres) and the share of frames it misses an object.
  struct KERN_BLUEPRINT_TYPE DetectorModel { f32 sigma_abs = 0, sigma_rel = 0, dropout = 0; u64 seed = 1; };
  bool set_walker_detector(ActorId id, const DetectorModel& model);
  /// True when the next fixed step starts a control tick that is also a play decision (25 Hz).
  bool walker_play_due(ActorId id) const;
  /// Whether the play network drives walker `id` now.
  bool walker_playing(ActorId id) const;
  /// Head camera of walker `id`: is `target` in its picture with nothing in between?
  bool walker_sees(ActorId id, ActorId target, bool& visible, f32& bearing, f32& distance) const;
  /// The current behaviour of walker `id` ("Wander", "Chill"... "" = none).
  std::string walker_state(ActorId id) const;
  /// Every walker actor of the running world.
  std::vector<ActorId> walkers() const;

 private:
  struct Visual;
  struct CityVisual;
  friend struct CityPicking;  // editor hit testing, internal to the engine
  friend struct WeatherField;
  std::unique_ptr<WeatherField> weather_;  // allocated only by the weather gameplay nodes
  struct SimBody;
  struct SimJoint;
  struct WalkerBrain;
  struct Traffic;
  class LogicHost;

  physics::Body create_body(const BodyPlan& plan);
  void sync_actor_mesh(const Actor& a, const Mat4& world);
  void sync_city(const Actor& a, const Mat4& world);
  void remove_visual(ActorId id);
  void sync_ground(const WorldSettings& w);
  Material material_for(const MaterialDesc& m, u32* texture) const;
  /// `alpha` blends from the previous fixed step's poses to the current ones (render interpolation).
  void compute_world_matrices(f32 time, f32 alpha = 1);
  Mat4 animated_local(const Actor& a, f32 time) const;
  void fixed_step(const PlayInput& input, f32 dt);
  void drive_player(const PlayInput& input, f32 dt);
  void drive_walker(const PlayInput& input, f32 dt);
  void create_walkers();
  void learn_motions();  // the level's learned motions become moves of its walkers (walker.cpp)
  const WalkerMove& walker_move(i32 index) const;  // WalkerBrain::skill: the robot's own or a learned one
  void hold_walker_pose(WalkerBrain& w);  // posing: holds the joint angles measured now, at rest
  void drive_walkers(f32 h);
  void sense_walker(WalkerBrain& w);
  void think_walker(WalkerBrain& w, f32 dt);  // the autonomous behaviour (walker_brain.cpp)
  // Kern's play layer (walker_play.cpp)
  void ensure_play(WalkerBrain& w) const;
  void play_walker(WalkerBrain& w, f32 dt);
  void sense_play(WalkerBrain& w, f32 dt);
  bool walker_play_available(const WalkerBrain& w) const;
  struct PolicyStatus { bool ground_pick = false, sit_stand = false, kick_left = false; };
  PolicyStatus walker_abilities(const WalkerBrain& w) const;  // which of its moves are loaded
  void run_controller(WalkerBrain& w, f32 obs[61]);  // robotd's controller: network, scale, low-pass
  /// Synthesises the ducks' calls ahead of time, one per frame, so speaking never stalls a frame.
  void warm_walker_voices();
  void walker_say(WalkerBrain& w, const char* tag);   // the duck's voice (one call, cutting the last)
  void walker_wheee(WalkerBrain& w, bool held);
  void voice_cue(WalkerBrain& w, const std::string& sound, bool silence = false);
  void idle_walker(WalkerBrain& w, bool still, f32 dt, f32 head[4]);  // the idle look-around (walker_brain.cpp)
  WalkerBrain* walker_brain(ActorId id) const;
  void drive_servos(f32 dt);
  void drive_traffic(f32 dt);
  void handle_events();
  void collect(ActorId pickup);
  void trigger(ActorId actor);
  void finish(GameStatus status, std::string message, bool jingle = true);
  void cue(const std::string& sound, Vec3 at, f32 volume = 1, f32 pitch = 1, bool spatial = true, audio::Bus bus = audio::Bus::sfx, ActorId actor = 0);
  void say(std::string message);
  void respawn_player();
  bool grounded(physics::Body body, f32 reach) const;
  void drive_soldier(const PlayInput& in, f32 dt);
  void fire_weapon(const PlayInput& in, const WeaponComponent& w);
  void update_health(f32 dt);
  void present_soldier(f64 now_ms);
  /// Soldier art: SpawnCity's articulated soldiers (also while editing), the first-person weapon
  /// and arms, muzzle flashes, tracers, decals, chips and brass (soldier_art.cpp).
  void present_soldier_art(f64 now_ms, f32 dt);
 public:
  struct KERN_BLUEPRINT_TYPE ArtStats { u32 rigs = 0, decals = 0, tracers = 0, chips = 0; bool view_model = false; };
  /// What the soldier art draws right now (tests, stats).
  ArtStats art_stats() const;
 private:
  void release_soldier_art();
  std::unique_ptr<SoldierArt, SoldierArtDelete> art_;
  std::unordered_set<ActorId> art_hidden_;  // actors drawn by a soldier rig instead of their meshes
  void replica_soldier(const PlayInput& in, f32 dt);
  void soldier_camera(Camera& cam, f32 dt, const PlayInput& in, const ControllerComponent& c);
  ActorId actor_for_body(physics::Body body) const;
  f32 a_eye_height(ActorId actor) const;
  void init_combat(ActorId id);
  void set_actor_alive(ActorId id, bool alive);
  void burst(Vec3 at, Vec3 color);

  Renderer& r_;
  NightWindows* windows_ = nullptr;
  u32 layers_ = 1;

  // presentation
  Level level_;                  // edited level (sync) or the running copy (start)
  const Project* project_ = nullptr;  // where the libraries the level does not have are found (set_project)
  std::string profile_;               // the project's device profile whose world settings a start lays on the level's
  FixedStep* fixed_step_ = nullptr;   // the program's fixed step (set_fixed_step)
  Level edit_level_;             // what sync() last saw (restored by stop())
  std::unordered_map<ActorId, std::unique_ptr<Visual>> visuals_;
  std::unordered_map<ActorId, std::unique_ptr<CityVisual>> cities_;
  std::unordered_map<u32, ActorId> mesh_owner_;
  std::unordered_map<ActorId, Mat4> world_;     // current world matrices
  struct TextureSlot { u32 handle = 0; bool requested = false, failed = false; };
  mutable std::unordered_map<std::string, TextureSlot> textures_;
  u32 ground_mesh_ = 0;
  u64 ground_key_ = 0;
  u32 traffic_mesh_ = 0;
  Particles particles_;
  bool particles_ready_ = false;
  LightPool lights_;
  f64 now_ms_ = 0;
  f32 time_of_day_ = 0.42f;

  // simulation
  SimMode mode_ = SimMode::none;
  u32 session_ = 0;
  bool paused_ = false;
  bool controllers_only_ = false;   // set_controllers_only
  physics::World physics_;
  physics::MouseGrab grab_;
  // A posed walker taken by its trunk (begin_grab): the hand moves the whole weightless robot - up
  // and down lifts it, forward and back pitches it (set_walker_pose_body).
  ActorId pose_drag_ = 0;
  Vec3 pose_drag_from_{};
  f32 pose_drag_lift_ = 0, pose_drag_pitch_ = 0;
  std::vector<std::unique_ptr<SimBody>> bodies_;
  std::unordered_map<ActorId, SimBody*> body_of_actor_;   // owner -> body
  std::unordered_map<u64, ActorId> actor_of_body_;
  std::vector<std::unique_ptr<SimJoint>> joints_;
  std::vector<std::unique_ptr<WalkerBrain>> walkers_;  // articulated robots and their policies
  std::vector<std::unique_ptr<WalkerMove>> learned_;   // the moves the level taught them (Level::motions)
  std::vector<std::unique_ptr<Traffic>> traffic_;
  std::unordered_map<ActorId, bool> alive_;
  struct Respawn { ActorId id; f32 at; };
  std::vector<Respawn> respawns_;
  std::vector<ActorId> order_;   // actors parents-first
  f64 accumulator_ = 0;
  u64 step_count_ = 0;             // fixed steps since start (sim_time_ = step_count_ / step_hz)
  f32 sim_time_ = 0;
  ActorId player_ = 0;
  void possess_character(bool on);
  void touched(physics::Shape shape, physics::Body body);
  void create_joints(const Actor& a);
  f32 shake_ = 0;
  Vec3 camera_eye_;
  // The player's body pose as drawn this frame (interpolated between physics steps): the
  // camera follows this, not the latest physics state, or fast bodies shake on screen.
  physics::Pose presented_player_;
  ActorId presented_player_id_ = 0;
  f32 camera_yaw_ = 0, camera_pitch_ = 18, camera_zoom_ = 1;
  bool camera_reset_ = true;
  // network client: replaying its own player's commands (no sounds) / predicting it (no rules: what it
  // touches, the server decides)
  bool muted_ = false, predicting_ = false;
  bool interior_view_ = false, camera_latch_ = false;  // vehicles: the low interior view (no chassis drawn)
  f32 interior_ground_ = 0;
  f32 fov_kick_ = 0;                 // degrees added to the vehicle camera's view with throttle and boost
  Hud hud_;
  u32 broken_joints_ = 0;
  std::vector<std::string> events_;
  std::vector<SoundCue> cues_;
  PlayInput last_input_;
  // sound state
  std::unordered_map<ActorId, f32> last_impact_;
  std::unordered_map<u64, std::string> shape_sound_;  // impact sound of each shape that has one
  /// One player's controller state (the local one and every remote one).
  struct Pawn {
    ActorId actor = 0, source = 0;
    std::vector<ActorId> actors;      // the pawn's actors (root first)
    PlayInput input;                  // remote players: their latest input
    // network play: a remote soldier's commands (queue_pawn_commands), the steps it may still run
    bool commanded = false;
    std::vector<PawnCommand> commands;  // ascending sequence
    u32 command_last = 0;               // the last command it ran
    f32 command_credit = 0;
    u32 starved = 0;                    // driven: steps without a command since its last motion was sent
    f32 clock = 0;                      // seconds of its own steps (taps are timed by it: the same on server and client)
    f32 facing = 0;                     // character: the direction it faces (radians), once it walked
    bool faces = false;
    f32 yaw = 0;                      // camera yaw for camera-relative movement (degrees)
    Vec3 spawn_position;
    Quat spawn_rotation;
    bool jump_latch = false, was_boosting = false, airborne = false, boost_latch = false;
    f32 boost = 1, fall_speed = 0, stride = 0;
    f32 boost_hold = 0;               // a tap on boost still boosts this long (s)
    f32 lift_hold = 0;                // hover car: a tap on lift still thrusts this long (s)
    f32 boost_pulse = 0;              // seconds to the next thruster pulse sound
    bool lifting = false;             // hover car: the lift thrusters fire
    f32 flip = 0, flip_dir = 0;       // hover car: seconds left of a kickflip, its side (+1 right)
    f32 tap_time = -10, tap_dir = 0;  // last steering tap (double tap left / right: kickflip)
    bool steer_released = true;
    f32 grip = 7.5f;                  // lateral grip rate (the handbrake lowers it: drift)
    u32 steps = 0;
    f32 steer_vis = 0, pitch_vis = 0, last_forward = 0;
    // Character players walk with Box3D's kinematic mover instead of fighting the solver.
    physics::CharacterMover mover;
    bool use_mover = false;
    f32 mover_lift = 0;               // body origin above the feet
    // soldier
    f32 pitch = 0;                    // aim pitch (degrees, positive looks down)
    f32 crouch = 0;                   // 0 standing .. 1 crouched
    f32 coyote = 0, jump_buffer = 0;  // seconds
    i32 mag = 0, reserve = 0;
    f32 next_fire = 0, reload_until = -1, spread = 0;
    bool fire_latch = false;
    u32 shots = 0;
    f32 respawn_at = -1, protected_until = 0;
    std::vector<std::pair<f32, Vec3>> history;  // (sim time, feet) for lag compensation
    u8 hit_count = 0, damage_count = 0;          // replicated feedback counters
    bool hit_head = false, hit_kill = false;
    f32 damage_from_yaw = 0;                     // world yaw the last damage came from
    Vec3 seen_feet, seen_vel;                    // replicas: presented feet and their velocity
    bool seen_valid = false;
    f32 client_next_fire = 0;                    // replicas: predicted fire timing (camera kick)
    PlayInput prev_input;                        // input actions: edges for logic events
    f32 teleport_until = 0;                      // teleporters: no instant return trip
  };
  struct HealthState {
    f32 hp = 100, armor = 0, last_damage = -1e9f;
    bool dead = false;
    f32 respawn_at = -1;
  };
  std::unordered_map<ActorId, HealthState> health_;
  std::vector<ShotEvent> shots_;
  Camera view_camera_;
  Mat4 view_hand_;
  bool view_hand_valid_ = false;
  bool view_valid_ = false;
  // camera feel (local player)
  f32 bob_phase_ = 0, bob_weight_ = 0, recoil_pitch_ = 0, recoil_yaw_ = 0, recoil_roll_ = 0, shake_energy_ = 0, land_dip_ = 0;
  f32 fov_now_ = 0, look_rate_x_ = 0, look_rate_y_ = 0, aim_blend_ = 0;
  Vec3 view_aim_point_{};
  f32 view_aim_hold_s_ = 0;
  bool view_aim_set_ = false, view_aim_snap_ = false;
  f64 view_aim_until_ms_ = -1;
  u32 viewmodel_mesh_ = 0, flash_mesh_ = 0, tracer_mesh_ = 0;
  f64 flash_until_ = 0;
  Vec3 flash_at_;
  struct Tracer { Vec3 from, to; f64 born = 0; };
  std::vector<Tracer> tracers_;
  std::vector<std::unique_ptr<Pawn>> pawns_;
  Pawn idle_pawn_;                    // state target when nobody is possessed
  Pawn* pw_ = &idle_pawn_;            // the pawn being driven
  Pawn* local_ = nullptr;             // the pawn this machine controls
  Pawn* pawn_of(ActorId actor);
  std::vector<std::pair<ActorId, bool>> alive_changes_;
  // logic
  void start_logic();
  void logic_fire(const char* type, ActorId actor, ActorId other, std::vector<std::pair<std::string, logic::Value>> extra = {}, std::string key = {});
  void logic_inputs(Pawn& pawn, const PlayInput& in);
  static void control_to_motion(const Pawn& p, PawnMotion& m);
  static void motion_to_control(const PawnMotion& m, Pawn& p);
  bool driven_mode(ControlMode m) const { return m == ControlMode::rolling || m == ControlMode::vehicle || m == ControlMode::hovercar || m == ControlMode::flyer; }
  /// One step of this machine's player on a replica (predict_local): `effects` off - no sound, no feel.
  void predict_physics_step(f32 dt, bool live);
  struct SoldierStep { bool jumped = false, landed = false, sprint = false; f32 fall = 0; Vec3 jumped_at; };
  /// One command of a soldier's movement (crouch, speeds, jump, the mover's step): what the server
  /// runs for every command and a client for its own (drive_soldier, predict_local).
  SoldierStep soldier_move(Pawn& p, const ControllerComponent& c, const PlayInput& in, f32 dt, bool dead, physics::Body body);
  void soldier_footsteps(Pawn& p, f32 dt);
  /// A remote soldier's queued commands for one fixed step (queue_pawn_commands). False: no soldier.
  bool run_commands(Pawn& pawn, f32 h);
  void interact(Pawn& pawn);
  std::unique_ptr<LogicHost> logic_host_;
  std::unique_ptr<logic::Runtime> logic_;
  std::unique_ptr<InterpretedJobs> logic_jobs_;   // (the jobs of its Blueprints the interpreter runs: defined while its logic runs - interpreted_jobs.h)
  u32 logic_seed_ = 0x9e3779b9u;
  logic::WorldId world_id_ = 0;   // (world_id: new at every start)
  bool logic_events_ = false;
  bool starting_replica_ = false;
  std::map<std::pair<ActorId, ActorId>, int> overlaps_;  // (sensor, visitor) -> shapes inside       // start() for a network replica: no logic           // the level has graphs: shapes report sensor / hit events
  std::vector<PropertyChange> prop_changes_, prop_log_;
  std::vector<SpawnChange> spawn_changes_, spawn_log_;
  Level templates_;   // the level's templates and their children (start: not in level_)
  /// The template of that name (null with the reason: the level's templates named).
  const Actor* find_template(std::string_view name) const;
  /// A copy of the template `src` with its children at `at` (root's id `id`, 0: the next free): actors, presentation,
  /// bodies, joints - what spawn and add_pawn share; empty with the reason (the ids are taken).
  std::vector<ActorId> place_copy(const Actor& src, const Transform& at, ActorId id);
  /// The copies' Blueprints, and their Begin Play now (in the running step's budget).
  void begin_copies(const std::vector<ActorId>& created);
  std::unordered_map<ActorId, std::pair<Vec3, Quat>> replica_poses_;
};

/// A Blueprint running in a world's logic, as the logic shows it (blueprints_running).
struct KERN_BLUEPRINT_TYPE BlueprintRunning {
  std::string name;             // its actor's name ("Level": the level's own)
  std::string tier;             // how it runs: "interpreter", "compiled (WebAssembly)", "compiling", "native C++"
  std::size_t functions = 0;    // the functions of its graph
  std::size_t nodes = 0;        // ... and its nodes
  bool disabled = false;        // stopped after an error (logic::Instance::disabled)
};
/// The Blueprints a logic runs, in the order it runs them (logic::Runtime::instances): what a Blueprint or a tool
/// shows of them - the node engine.blueprints_running.
std::vector<BlueprintRunning> blueprints_running(const logic::Runtime& logic);

}  // namespace kern::game
