// Kern Studio: the engine editor. One level open at a time, edited through
// viewports with Unreal-style navigation and transform gizmos, panels for the
// outliner, details, world settings and content, and Play / Simulate on the
// game runtime (kern/game/runtime.h). Everything here is C++; the browser page
// (kern/web/studio) draws panels from the JSON this class returns and forwards
// input (see kern/src/studio/api.cpp for the C ABI).
#pragma once

#include <array>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "kern/app/app.h"
#include "kern/core/json.h"
#include "kern/game/program.h"
#include "kern/game/project.h"
#include "kern/game/runtime.h"
#include "kern/game/net_game.h"
#include "kern/game/touch.h"
#include "kern/game/sound.h"
#include "kern/net/transport.h"
#include "kern/gfx/renderer.h"

namespace kern::studio {

using game::ActorId;

enum class Tool : u8 { select, translate, rotate, scale };
enum class Space : u8 { world, local };
enum class ViewType : u8 { perspective, top, bottom, left, right, front, back };
enum class ViewMode : u8 { lit, unlit, wireframe, collision };
enum class Layout : u8 { single, quad, two_columns };
enum class PlayState : u8 { editing, simulating, playing };
/// The Lehrer's stage (trainer.cpp): the Micro Duck weightless to be posed, or on the ground to try a motion.
enum class TrainerStage : u8 { none, pose, test };

const char* tool_name(Tool t);
const char* view_type_name(ViewType t);
const char* view_mode_name(ViewMode m);

struct ShowFlags {
  // Constraints (joints) are off by default: on, every chain, door and rope draws its debug lines.
  bool grid = true, icons = true, colliders = false, joints = false, contacts = false;
  bool bounds = false, stats = false, fog = true, sky = true, selection = true;
  bool robot_camera = true;  // while playing: a walker's head camera picture-in-picture and its ToF
};

/// Renderer layer bits used by Studio.
namespace layer {
enum : u32 {
  scene = 1u << 0,
  grid = 1u << 1,         // perspective ground grid
  icons = 1u << 2,        // lights, empties, player starts, cameras
  selection = 1u << 3,    // selection outline
  colliders = 1u << 4,    // physics debug lines
  wireframe = 1u << 5,    // wireframe view mode
  bounds = 1u << 6,
  joints = 1u << 7,       // joint and contact debug lines
  gizmo0 = 1u << 8,       // + viewport index (4 viewports)
  ortho_grid0 = 1u << 12, // + viewport index
  client0 = 1u << 16,     // + client index: worlds of network clients in multi-player Play
  level_hidden = 1u << 24, // the editor's level while the viewport shows the project's game world (its preview)
};
}

struct Rect {
  i32 x = 0, y = 0, w = 0, h = 0;  // drawing-buffer pixels, origin bottom-left
};

struct ViewCamera {
  Vec3 position{-24, -30, 18};
  f32 yaw = 51, pitch = -24;    // degrees: yaw 0 looks along +X, pitch < 0 looks down
  f32 fov = 70;
  f32 ortho_height = 40;        // orthographic views
  Vec3 ortho_center;            // orthographic views: the point at the centre
  Vec3 forward() const;
  Vec3 right() const;
};

enum class Drag : u8 { none, fly, pedestal, pan, orbit, dolly, gizmo, marquee, ortho_pan, grab, look, look_free };

struct Viewport {
  u32 index = 0;                // 0..3
  ViewType type = ViewType::perspective;
  ViewMode mode = ViewMode::lit;
  ShowFlags flags;
  ViewCamera camera;
  bool game_view = false;       // hides every editor helper (G)
  Rect rect;
  f32 css_width = 1, css_height = 1, dpr = 1;
  bool visible = false;
  // input
  Drag drag = Drag::none;
  u32 buttons = 0;              // bit 0 left, 1 right, 2 middle
  f32 x = 0, y = 0;             // pointer, css pixels
  f32 press_x = 0, press_y = 0;
  game::ActorId press_actor = 0;  // the actor under a left press (a marquee from it includes it)
  bool moved = false;           // the pointer moved since the press (a click otherwise)
  Vec3 pivot;                   // orbit / dolly pivot
  f32 fov_boost = 0;            // Z / C zoom while flying
  std::vector<u32> grid_meshes; // ortho grid of this viewport
  u32 gizmo_mesh = 0, gizmo_solid = 0;
  u64 gizmo_key = 0;
  u64 grid_key = 0;
};

struct GizmoDrag {
  bool active = false;
  Tool tool = Tool::translate;
  u32 axes = 0;                 // bits x, y, z; 7 = screen plane / uniform
  Vec3 pivot;
  Quat frame;                   // gizmo orientation (world or the primary actor's)
  Vec3 start_point;             // translate: hit point on the axis/plane
  f32 start_angle = 0, start_t = 0;
  f32 start_x = 0, start_y = 0;
  std::vector<std::pair<ActorId, Mat4>> start;  // selected roots with their start world matrices
  Vec3 delta;                   // translate (world)
  f32 angle = 0;                // rotate (degrees)
  Vec3 factor{1, 1, 1};         // scale
  bool duplicated = false;
  bool moved = false;
  bool surface = false;         // dragged by the actor itself: slides over surfaces under the cursor
  f32 lift = 0;                 // surface drag: grab point height above the selection's bottom
  u32 viewport = 0;
  game::Level before;           // the level when the drag started (undo / cancel)
  game::Level base;             // the level the live preview starts from (before + Alt-duplicates)
  std::vector<ActorId> selection_before;  // the selection when the drag started (before an Alt-duplicate)
};

/// One step of the undo history. Every step stores the complete document after
/// the change, so undo and redo are exact (no inverse operations to drift) and
/// depend only on the sequence of edits, never on timing.
struct HistoryEntry {
  std::string label;
  game::Level level;                       // document after this step
  game::Project project;                   // the project after this step (its settings, levels, program Blueprints)
  u64 project_rev = 0;                     // which state of the project that is (Studio::project_rev_)
  std::vector<ActorId> selection_before;   // selection when the step began (restored by undo)
  std::vector<ActorId> selection_after;    // selection after the step (restored by redo)
  std::string merge_key;                   // property edits: path + targets
  std::string transaction;                 // page token of one continuous interaction (slider, scrub, colour drag)
  u64 serial = 0;                          // identity of this state (dirty tracking)
};

struct Snap {
  bool grid = true, rotation = true, scale = false;
  f32 grid_size = 0.5f, rotation_step = 15, scale_step = 0.25f;
};

struct Preferences {
  i32 camera_speed = 4;         // 1..8
  f32 mouse_sensitivity = 1;
  bool invert_y = false;
  Layout layout = Layout::single;
  bool orbit_around_selection = true;
  f32 autosave_seconds = 2;
};

struct LogLine {
  std::string level;            // info, warn, error
  std::string text;
  f64 time = 0;
};

struct UiAction {
  json::Value data;
};

class StudioAppHost;

class Studio {
  friend class StudioAppHost;   // (Play Project's host: the editor's pointer capture - push_ui, active_view_)

 public:
  Studio();
  ~Studio();
  Studio(const Studio&) = delete;
  Studio& operator=(const Studio&) = delete;

  /// `player_only`: no editor, the level plays full screen (exported games).
  bool init(Renderer* renderer, game::NightWindows* windows, bool player_only = false);

  // ---- per frame ----
  void frame(f64 now_ms);
  void set_viewport_rect(u32 index, Rect rect, f32 css_width, f32 css_height, f32 dpr, bool visible);
  /// Pointer: type 0 down, 1 move, 2 up, 3 cancel, 4 wheel, 5 leave. buttons: DOM bits.
  json::Value pointer(u32 viewport, u32 type, f32 x, f32 y, i32 button, i32 buttons, u32 modifiers, f32 wheel);
  /// Touch / pen fingers on the active viewport while playing (engine touch controls). True when used.
  bool touch_pointer(u32 type, i32 id, f32 x, f32 y, f64 time_ms);
  const game::InputArbiter& input_device() const { return input_; }
  /// The camera of the possessed player this frame (Play).
  const Camera& play_camera() const { return play_camera_; }
  const game::TouchControls& touch_controls() const { return touch_ctl_; }
  /// Keyboard (key = KeyboardEvent.key, code = KeyboardEvent.code). modifiers: 1 shift, 2 ctrl/meta, 4 alt.
  json::Value key(std::string_view key, std::string_view code, bool down, u32 modifiers, bool repeat);
  void blur();
  /// Pointer-lock look deltas while playing (css pixels).
  void look(f32 dx, f32 dy);

  // ---- protocol ----
  json::Value command(const json::Value& cmd);
  json::Value state();          // full panel state (outliner, details, menus, ...)
  json::Value status();         // per-frame state (hud, stats, camera, overlays)
  u64 revision() const { return revision_; }
  json::Value take_ui();
  /// Autosave (see docs/studio.md, "Wiederherstellen"): the level text when a change is due
  /// and the document has unsaved changes, else empty. A due change that leaves the
  /// document clean (undone back to the saved state) writes nothing; it asks the host to
  /// drop the stored copy instead (take_autosave_discard).
  std::string take_autosave(f64 now_ms);
  /// True once when the host's stored autosave belongs to this document and no longer
  /// holds unsaved work (saved, or undone back to the saved state). The host deletes it.
  bool take_autosave_discard();

  // ---- user settings (docs/studio.md, "Einstellungen") ----
  // Preferences, snapping, coordinate space, sound on/off and per viewport its type, view mode,
  // field of view and show flags. The host keeps only the user's own choices: a setting the
  // user never changed follows the defaults of the running build, also when they change.
  /// Every user setting with its current value, flat: {"cameraSpeed": 4, "viewport0.show.joints": false, ...}.
  json::Value settings_json() const;
  /// Every user setting with its default value.
  static json::Value default_settings_json();
  /// Applies stored choices (unknown keys and invalid values are skipped); they count as the
  /// user's own choices. Returns how many were applied.
  u32 apply_settings(const json::Value& values);
  /// Every setting back to its default; none counts as the user's choice any more.
  void reset_settings();
  /// The user's own choices {key: value} once after they changed (settings changed by the user
  /// since the start or loaded with apply_settings), else null. The host stores this object.
  json::Value take_settings();
  /// Unsaved changes: the current history state differs from the saved one.
  bool dirty() const { return history_.empty() || history_[history_index_].serial != saved_serial_; }
  const std::vector<LogLine>& log() const { return log_; }
  std::vector<std::string> pending_textures();
  bool texture_pixels(const std::string& id, i32 w, i32 h, const u8* rgba);
  std::string texture_source(const std::string& id) const;

  // ---- audio (the host pulls rendered PCM; see kern/web/audio.mjs) ----
  /// Starts the mixer at the output device's rate. Without it the studio is silent.
  bool audio_init(u32 sample_rate);
  bool audio_ready() const { return mixer_->ready(); }
  /// Interleaved stereo of the next `frames` frames.
  void audio_render(f32* out, u32 frames);
  audio::Mixer& mixer() { return *mixer_; }
  game::SoundBank& sound_bank() { return *bank_; }
  game::GameAudio& game_audio() { return *game_audio_; }
  /// Imported sounds that need decoded PCM from the host.
  std::vector<std::string> pending_sounds() const;
  std::string sound_source(const std::string& id) const;
  bool sound_pcm(const std::string& id, const f32* samples, u32 frames, u32 channels, u32 rate);
  void sound_failed(const std::string& id, const std::string& reason);
  /// Plays a sound reference on the UI bus (the details panel's preview button). One at a time.
  void preview_sound(const std::string& ref, f32 volume = 1, f32 pitch = 1);
  void stop_preview();
  bool previewing() const;
  /// Adds an imported sound (a data: URL) as one undo step; returns its id.
  std::string import_sound(const std::string& name, const std::string& src, f32 duration);
  bool remove_sound(const std::string& id);
  void set_muted(bool muted);
  bool muted() const { return game_audio_->muted(); }

  // ---- multiplayer ----
  /// Play with several players in this editor (Unreal's "Number of Players"): the
  /// level's world is a listen server, every further player a network client with
  /// its own world and viewport, connected through an in-process network.
  struct NetPlaySettings {
    i32 players = 1;                      // 1..4
    net::SimulatorSettings network;       // latency, jitter, loss for the local players
  };
  NetPlaySettings& net_play() { return net_play_; }
  /// Real network play (browser host transport, see kern/web/studio/game.mjs KernNet).
  bool net_host();
  bool net_join(u64 server);
  void net_stop();
  net::HostTransport& host_transport() { return host_transport_; }
  game::NetGame* net_game() { return net_.get(); }
  /// World a viewport shows (the main world or a client's).
  game::GameWorld& world_of(u32 viewport);

  // ---- direct API (commands call these; tests use them) ----
  const game::Level& level() const { return level_; }
  game::Level& edit_level() { return level_; }
  bool load_level(game::Level level, bool reset_history = true);
  bool load_level_text(std::string_view text, std::string_view name);
  std::string level_text() const;
  /// The project the open level belongs to (kern/game/project.h): its settings, levels, start level and the
  /// program's Blueprints. A new Studio has a project "Untitled" without levels.
  const game::Project& project() const { return project_; }
  /// Opens a project (.kproject text) with its levels (`levels`: path as the project's "levels" name it, the level's
  /// text): the project holds their texts (Project::level_texts - what Play's "Start Level" starts) and its start
  /// level is the open level. False - `error` says where and why - and nothing changes for a project that does not
  /// read, a level of it that is not given (all are named) or does not read, a level given that is none of its, or
  /// a program Blueprint that shares a name with a Blueprint of one of its levels (game::library_conflicts).
  bool load_project_text(std::string_view text, const std::vector<std::pair<std::string, std::string>>& levels, std::string* error = nullptr);
  std::string project_text() const { return game::to_text(project_); }
  /// The project has changes since it was opened, made or saved.
  bool project_dirty() const { return project_rev_ != project_saved_rev_; }
  /// Applies a modification as one undo step (label shows in the history). `fn`
  /// edits the level in place and may change the selection; returning false
  /// rolls both back. A change that leaves the document identical adds no step.
  template <typename F> bool edit(const char* label, F&& fn) {
    if (!editable()) { report("Stop playing to edit the level", "warn"); return false; }
    game::Level before = level_;
    game::Project project_before = project_;
    std::vector<ActorId> selection_before = selection_;
    project_touched_ = false;
    if (!fn(level_)) {
      level_ = std::move(before);
      project_ = std::move(project_before);
      project_touched_ = false;
      program_view_stale_ = true;
      selection_ = std::move(selection_before);
      coalesce_.clear();
      transaction_.clear();
      changed();
      return false;
    }
    commit(label, std::move(before), std::move(selection_before), &project_before);
    return true;
  }
  /// The document takes changes: while editing, and in the Lehrer's workspace (its stage is a
  /// simulation of its own, not the level; what the duck is taught there belongs to the level).
  bool editable() const { return play_ == PlayState::editing || trainer_open(); }
  void undo();
  void redo();
  /// Moves to history step `index` through the intermediate steps (same result as repeated undo/redo).
  bool jump_history(std::size_t index);
  bool can_undo() const { return history_index_ > 0; }
  bool can_redo() const { return history_index_ + 1 < history_.size(); }
  const std::vector<HistoryEntry>& history() const { return history_; }
  std::size_t history_index() const { return history_index_; }
  /// Marks the current state as saved (dirty() becomes false until the next change).
  void mark_saved();
  /// Opens a level from the host's autosave: like opening it, but the document stays
  /// unsaved (dirty) - its content is in no file - and the stored autosave belongs to it.
  bool restore_autosave(std::string_view text, std::string_view name);
  static constexpr std::size_t kMaxHistory = 500;

  // selection
  const std::vector<ActorId>& selection() const { return selection_; }
  ActorId primary() const { return selection_.empty() ? 0 : selection_.back(); }
  void select(const std::vector<ActorId>& ids, bool add = false, bool toggle = false);
  void select_all();
  void deselect();
  bool selected(ActorId id) const;
  /// Selected actors without selected ancestors (the ones to move).
  std::vector<ActorId> selection_roots() const;

  // actors
  ActorId spawn(const std::string& item, std::optional<Vec3> at = {}, const std::string& sound = {});
  ActorId add_actor(game::Actor actor, bool select_it = true);
  void delete_selection();
  void delete_selection(const char* label);
  void duplicate_selection(Vec3 offset = {});
  /// Alt-drag: copies the selection into the level without an undo step (the drag commits it).
  void duplicate_in_place();
  void copy_selection();
  bool paste();
  void cut_selection();
  bool attach(const std::vector<ActorId>& children, ActorId parent);
  /// Re-parents inside an edit step, keeping world placements (0 = top level).
  static void reparent(game::Level& level, const std::vector<ActorId>& children, ActorId parent);
  bool rename(ActorId id, const std::string& name);
  void group_selection();
  void snap_to_floor();
  void set_hidden(const std::vector<ActorId>& ids, bool hidden);
  void focus_selection(i32 viewport = -1);
  /// Consecutive edits of the same property with the same non-empty `transaction`
  /// token (one slider drag, one scrub) form a single undo step.
  bool set_property(const std::string& path, const json::Value& value, const std::string& transaction = {});
  bool set_world_property(const std::string& path, const json::Value& value, const std::string& transaction = {});
  /// A Micro Duck's weight (Details › Weight and centre of mass: "duck.mass", "duck.head" in g, "duck.headForward",
  /// "duck.headUp" in mm) on the duck the primary actor is a part of.
  bool set_duck_property(const std::string& path, const json::Value& value, const std::string& transaction = {});
  bool add_component(const std::string& type);
  bool remove_component(const std::string& type, i32 index);
  void keep_simulation_changes();

  // the Lehrer's workspace (trainer.cpp, docs/lehrer.md)
  /// Opens the workspace: the Micro Duck alone on a stage in the viewport, weightless, to be posed
  /// by hand. The stage is a simulation of its own; the level stays open and is not touched.
  bool open_trainer();
  /// Back to the level: the viewport, the tool and the selection as they were.
  void close_trainer();
  bool trainer_open() const { return trainer_.stage != TrainerStage::none; }
  TrainerStage trainer_stage() const { return trainer_.stage; }
  /// The stage's Micro Duck (its trunk), 0 while the workspace is closed.
  ActorId trainer_duck() const { return trainer_.duck; }
  /// The motion being taught: one of the level's (Level::motions), or a new one that enters the
  /// level with its first change.
  const game::MotionAsset& trainer_motion() const;

  // play
  /// Play or Simulate. Play plays the project's game where it has one (plays_project_game); `level`: the open level
  /// alone all the same (Play > Play Level - a level's own test in the editor).
  bool play(game::SimMode mode, bool level = false);
  /// Play Project (docs/studio.md "Play Project"): the project's program as the game runs it - its program Blueprints
  /// on a logic runtime of their own (game::Program), the one that implements App started on an Engine of the
  /// editor's renderer in the editor's host (pointer lock, widgets: AppHost) - start, update each frame, stop. The
  /// App's camera fills the active viewport, the editor's scene is off; keys go to the Engine's Input (Escape stops),
  /// its mixer is heard, its widgets are in the state ("projectPlay"). What the App starts - a GameWorld of a level
  /// of the project, the next level - is its own; the project's levels are their texts, the open level as it is now.
  /// False with the reason (reported, and in `error`): Play or Simulate runs, the program does not start (its reason:
  /// no App, two, a Blueprint with errors ...), the App does not.
  bool play_project(std::string* error = nullptr);
  /// Play (Alt+P, the toolbar's Play) plays the project's game when there is one: a project whose program has an App
  /// (its game, kern/docs/project.md) with its start level open - as Unreal's Play runs the game, not the bare level.
  /// Simulate stays the level's.
  bool plays_project_game() const;
  bool playing_project() const { return project_play_ != nullptr; }
  /// The world of the project's game in the viewport while editing (docs/studio.md "Die Welt des Spiels im Viewport"):
  /// where Play plays the game (plays_project_game), its App runs - its update, not its drawing, no input, no sound, no
  /// widgets - and the editor's cameras look at the world it builds (SpawnCity's city from the map); the editor's own
  /// level meshes rest meanwhile. An edit of the level or the project starts it anew once the edits pause.
  bool previewing_project() const { return project_preview_ != nullptr; }
  game::Program* preview_program();
  /// The playing program's Engine (null: no Play Project) - its Input, widgets, mixer.
  Engine* project_engine();
  /// The playing program (null: no Play Project) - its runtime, what it said.
  game::Program* project_program();
  void stop();
  void toggle_pause();
  void eject();
  PlayState play_state() const { return play_; }
  game::GameWorld& world() { return *world_; }
  const Preferences& prefs() const { return prefs_; }

  // tools
  void set_tool(Tool t);
  Tool tool() const { return tool_; }
  Space space() const { return space_; }
  Snap& snap() { return snap_; }
  Preferences& preferences() { return prefs_; }
  Viewport& viewport(u32 i) { return views_[i < 4 ? i : 0]; }
  u32 active_viewport() const { return active_view_; }
  void set_layout(Layout l);
  void set_view_type(u32 viewport, ViewType t);
  GizmoDrag& gizmo() { return gizmo_; }

  // queries used by input handling and tests
  ActorId pick(u32 viewport, f32 x, f32 y, Vec3* hit_point = nullptr);
  bool ray(const Viewport& v, f32 x, f32 y, Ray& out) const;
  bool to_screen(const Viewport& v, Vec3 world, f32& x, f32& y) const;
  Camera camera_of(const Viewport& v) const;
  /// Gizmo handle under the pointer (0 none; axis bits as GizmoDrag::axes).
  u32 gizmo_hit(const Viewport& v, f32 x, f32 y) const;
  void report(const std::string& text, const char* level = "info");

 private:
  /// Records the step; false (and no step) when the document did not change.
  bool commit(const char* label, game::Level before, std::vector<ActorId> selection_before, const game::Project* project_before = nullptr);
  void touch() { ++revision_; }
  void changed();
  void step_history(bool forward);
  // viewports
  void update_cameras(f32 dt);
  void render_viewport(Viewport& v, f64 now_ms);
  void begin_drag(Viewport& v, Drag d);
  void apply_drag(Viewport& v, f32 dx, f32 dy, u32 modifiers);
  void end_drag(Viewport& v);
  void click(Viewport& v, f32 x, f32 y, u32 modifiers);
  void marquee_select(Viewport& v, u32 modifiers);
  Vec3 orbit_pivot(Viewport& v);
  f32 camera_speed() const;
  // gizmo
  bool gizmo_visible(const Viewport& v) const;
  bool gizmo_frame(Vec3& pivot, Quat& frame) const;
  f32 gizmo_scale(const Viewport& v, Vec3 pivot) const;
  void begin_gizmo(Viewport& v, u32 axes, u32 modifiers);
  void update_gizmo(Viewport& v);
  /// Drag the selection by grabbing an actor: it follows the cursor over whatever
  /// surface is underneath (other actors, the ground), resting on it.
  void begin_surface_drag(Viewport& v, Vec3 grab_point);
  void update_surface_drag(Viewport& v);
  /// Surface under the cursor ignoring the given actors (and their children).
  bool surface_under(const Viewport& v, f32 x, f32 y, const std::vector<ActorId>& ignore, Vec3& point);
  void end_gizmo(bool accept);
  void build_gizmo_meshes(Viewport& v);
  // overlays
  void sync_overlays();
  void sync_grid(Viewport& v);
  void sync_perspective_grid(const Viewport& v);
  void sync_selection_outline();
  void sync_icons();
  void sync_debug_lines();
  void sync_bounds();
  void sync_duck_mass();
 public:
  /// Is the selected duck's centre of mass drawn (sync_duck_mass)?
  bool duck_mass_shown() const;
 private:
  void sync_wireframe();
  u32 upload_lines(u32& id, const std::vector<f32>& positions, const std::vector<f32>& colors, u32 layers, bool on_top = false);
  // panels
  json::Value outliner_json() const;
  // logic editor (logic_edit.cpp)
  json::Value logic_command(const std::string& name, const json::Value& c);
  json::Value logic_json() const;
  json::Value logic_trace_json() const;
  json::Value logic_palette(const json::Value& c) const;
  u32 logic_owner_ = 0;
  /// The logic editor shows a program Blueprint (logic_owner_ is then its place in project_.blueprints + 1), not one
  /// of the level. The editor sees the program's Blueprints as owners like a level's: logic_level() is then a level
  /// without a world whose actors are the program's Blueprints (id = place + 1, name = the Blueprint's), so finding
  /// libraries, types of the project and other Blueprints is one way for both.
  bool logic_program_ = false;
  mutable game::Level program_view_;
  mutable bool program_view_stale_ = true;
  /// The Blueprints the logic editor works in: the level's, or the program's (program_view_).
  const game::Level& logic_level() const;
  /// Where a Blueprint of logic_level() finds libraries besides its own document: a world's also in the project.
  const game::Project* logic_project() const { return logic_program_ ? nullptr : &project_; }
  /// An edit of the Blueprints the logic editor works in, as one undo step: of the level, or of the program
  /// (then written back into project_).
  template <typename F> bool edit_logic(const char* label, F&& fn) {
    if (!logic_program_) return edit(label, fn);
    return edit(label, [&](game::Level&) {
      logic_level();
      if (!fn(program_view_)) return false;
      for (std::size_t i = 0; i < project_.blueprints.size() && i < program_view_.actors.size(); ++i)
        project_.blueprints[i].logic = *program_view_.actors[i].logic;
      project_touched_ = true;
      return true;
    });
  }
  json::Value project_command(const std::string& name, const json::Value& c);
  json::Value project_json() const;
  bool logic_open_ = false;
  std::string logic_view_ = "graph";
  /// The sheet the graph view shows, for each owner (0: the level's Blueprint): the function whose body it is, or ""
  /// - what stands in no function, the events (logic_edit.cpp, logic_json). Every Blueprint is shown sheet by sheet.
  std::map<u32, std::string> logic_sheets_;
  /// The nodes put on a function's sheet that no function has by its wires (yet): owner -> node -> that sheet - they
  /// stay where they were put while the editor runs (logic_json).
  std::map<u32, std::map<u32, std::string>> logic_loose_;
  /// The sheet a node of `owner`'s graph stands on: its function's by its wires (`bodies`: Graph::bodies), else the one
  /// it was put on in this session (logic_loose_), else the events' (""). One answer for what the view shows, what Find
  /// tells and what Reveal and a breakpoint open.
  std::string sheet_of(u32 owner, const logic::Graph& g, const std::unordered_map<u32, std::string>& bodies, u32 node) const;
  // Blueprint debugging: breakpoints (owner, node) pause the game after the step in which the node ran.
  std::vector<std::pair<u32, u32>> logic_breakpoints_;
  std::pair<u32, u32> logic_break_hit_{0, 0};
  void check_logic_breakpoints();
  void render_robot_camera(Viewport& v);
  struct { u32 viewport = 0; f32 w = 0, h = 0; ActorId walker = 0; } robot_view_;  // the robot camera last drawn (css px)
  json::Value details_json() const;
  json::Value world_json() const;
  json::Value duck_section(ActorId id) const;   // (details_json: the duck an actor is a part of)
  void duck_networks(json::Value& fields, const game::ControllerComponent& k) const;   // (details_json: a walker's brain)
  json::Value catalog_json() const;
  /// The standard materials (game::material_presets) as the Content Drawer shows them, group by group.
  json::Value materials_json() const;
  ActorId pick_target(u32 viewport, f32 x, f32 y, Vec3* point, u32* part, bool surface_only);
  /// Puts a standard material on actors - one undo step. The mesh of each actor named gets its look; those without a
  /// mesh are left. Returns how many got it (0: none of them has a mesh, or no such material - `why` says).
  u32 apply_material(const std::string& material, const std::vector<ActorId>& to, std::string* why = nullptr, u32 city_part = 0);
  json::Value menu_json(std::string_view name) const;
  json::Value dialog_json(std::string_view name, const json::Value& args) const;
  json::Value submit_dialog(std::string_view name, const json::Value& values);
  json::Value viewports_json() const;
  void push_ui(json::Value action);
  json::Value run(const json::Value& cmd);
  game::PlayInput play_input() const;
  // the Lehrer's workspace (trainer.cpp)
  struct Trainer {
    TrainerStage stage = TrainerStage::none;
    ActorId duck = 0;                       // the stage's Micro Duck
    std::string motion;                     // the level's motion being taught ("": the new one below)
    game::MotionAsset fresh;                // a new motion, not in the level before its first change
    std::string testing;                    // the learned move running on the test stage
    f32 lift = 0, pitch = 0;                // the posed robot's body: metres above standing, radians nose down (trainerBody)
    std::shared_ptr<const game::WalkerPolicy> walk;  // the walking network on the stage ("lehrer_walk")
    f32 show_time = 0;                      // where the walking network's show is (show_walk)
    // What the stage took over in the editor; close_trainer puts it back.
    struct Before {
      Layout layout = Layout::single;
      u32 active = 0;
      ViewType type = ViewType::perspective;
      ViewMode mode = ViewMode::lit;
      ViewCamera camera;
      Tool tool = Tool::translate;
      std::vector<ActorId> selection;
    } before;
  } trainer_;
  /// Runs `level` as the workspace's stage (a simulation that is not the level being edited).
  /// `mode`: Play for a stage whose duck is driven (its player: the Lehrer's walking network).
  bool start_stage(TrainerStage stage, const game::Level& level, ActorId duck, game::SimMode mode = game::SimMode::simulate);
  /// Frames the stage's duck in viewport 0.
  void frame_stage();
  json::Value trainer_command(const std::string& name, const json::Value& c);
  /// The walking network's stage, its duck standing at the start. Nothing restarts it: a duck that
  /// falls lies there, as the real one would, until "Again" stands it up. False when the stage did
  /// not start.
  bool start_walk_stage();
  void show_walk(f32 dt);
  json::Value trainer_json() const;
  json::Value motions_json() const;
  /// A change of the motion being taught as one undo step; a new motion enters the level with it.
  bool edit_motion(const char* label, const std::function<bool(game::MotionAsset&)>& fn);
  /// A new motion to teach: the home pose at its start, a name the level does not have yet.
  void fresh_motion();
  /// Ends Simulate / Play (and the stage) without a word: the world shows the level again.
  void end_simulation();

  // Play Project (project_play.cpp)
  struct ProjectPlay;
  std::unique_ptr<ProjectPlay> project_play_;
  std::string project_start_name_;   // the name of the project's start level as it opened (plays_project_game)
  std::unique_ptr<ProjectPlay> project_preview_;   // previewing_project
  u64 preview_scene_rev_ = 0, preview_project_rev_ = 0;
  std::string preview_level_;        // the level the preview started from (an edit: another text)
  f64 preview_changed_ms_ = -1;      // the last edit while previewing (a new start once they pause)
  f64 preview_started_ms_ = 0;       // when the world shown now started (status worldPreview.since)
  std::string preview_refused_;      // the state a preview failed for, and why (not tried again for it)
  // The project's Blueprints - its program's and its start level's - that have no class in the editor yet (changed, or
  // new): the page compiles their C++ (projectClasses) and loads the classes into the editor (kern/docs/studio.md
  // "Klassen"). Until then the game's world in the viewport stays as it was, and Play Project, Play and Simulate wait;
  // no Blueprint runs in the interpreter or the JIT. Worked out again when the project, the scene or the classes the
  // editor has change.
  std::string classes_of_;
  std::vector<std::string> classes_missing_;
  // What was asked for while they were compiled - Play Project, or Play / Simulate of the level -: it starts when they are in
  struct AfterClasses {
    bool project = false;
    game::SimMode mode = game::SimMode::play;
    bool level = false;
    std::string move;   // the motion the level's Micro Duck plays once the simulation runs (the Lehrer's "In the level")
  };
  std::optional<AfterClasses> play_after_classes_;
  /// The level's first Micro Duck plays the motion (the simulation runs): "" or why not.
  std::string level_duck_plays(const std::string& move);
  std::string classes_failed_;        // the state of the project (classes_state) whose classes could not be compiled
  // Does the host compile the classes the editor has not (the page with its compiler: classesCompiler)? A host that does
  // not - a test of the editor's C++ - runs the project's Blueprints as the runtime finds them.
  bool compiles_classes_ = false;
  const std::vector<std::string>& classes_missing();
  /// What a compilation of the missing classes is for: exactly those Blueprints as they are (their names and the keys
  /// of their graphs, game::blueprints_without_class) and which attempt at them it is. Moving an actor or changing a
  /// setting leaves it - the compilation under way goes on -, a change to one of the Blueprints makes it another; Play
  /// asked for again after a compilation failed is the next attempt (the compiler may have been out of reach).
  std::string classes_state();
  u64 classes_keys_ = 0;
  u32 classes_attempt_ = 0;
  void update_world_preview(f64 now_ms);
  bool start_world_preview();
  void stop_world_preview();
  void frame_project(f64 now_ms, f32 dt);
  void stop_project();
  bool project_key(std::string_view code, bool down, bool repeat);
  /// Play Project: the mouse of the active viewport is the game's, as Unreal's Play In Editor gives it
  /// (project_play.cpp).
  json::Value project_pointer(u32 index, u32 type, f32 x, f32 y, i32 buttons, f32 wheel_delta);
  void project_look(f32 dx, f32 dy);
  void project_pointer_locked(bool locked);
  bool project_touch(u32 type, i32 id, f32 x, f32 y);
  void project_touch_release();
  Renderer* r_ = nullptr;
  game::NightWindows* windows_ = nullptr;
  std::unique_ptr<game::GameWorld> world_;
  bool ready_ = false, player_only_ = false;
  game::Level level_;
  game::Project project_;
  // Which state the project is in: a new number for each change (an edit that touched it says so: project_touched_),
  // so neither the history nor "dirty" compares projects (a program of many Blueprints is large).
  bool project_touched_ = false;
  u64 project_rev_ = 0, project_saved_rev_ = 0, next_project_rev_ = 1;
  std::vector<HistoryEntry> history_;
  std::size_t history_index_ = 0;
  std::string coalesce_;                  // merge key of the edit being committed
  std::string transaction_;               // transaction token of the edit being committed
  u64 next_serial_ = 1, saved_serial_ = 0;
  f64 save_due_ = -1;
  bool autosave_owned_ = false;           // the host's stored autosave is a copy of this document
  bool autosave_discard_ = false;         // ... and should be deleted (take_autosave_discard)
  std::vector<ActorId> selection_;
  ActorId picked_city_ = 0;
  u32 picked_part_ = 0;  // only a single viewport selection can identify a generated object
  std::vector<game::Actor> clipboard_;
  std::array<Viewport, 4> views_;
  u32 active_view_ = 0;
  Tool tool_ = Tool::translate;
  Space space_ = Space::world;
  Snap snap_;
  Preferences prefs_;
  json::Value settings_seen_;             // settings_json() at the last take_settings
  std::vector<std::string> settings_chosen_;  // keys the user set (sorted)
  bool settings_due_ = false;             // take_settings has news for the host
  void note_settings();                   // compares with settings_seen_, records the user's changes
  GizmoDrag gizmo_;
  u32 gizmo_hover_ = 0;
  PlayState play_ = PlayState::editing;
  bool paused_ = false;
  bool ejected_ = false;
  bool observing_ = false;  // Play started with the level's observer camera (world.observer)
  // Fingers on a free (ejected / simulating) camera: one grabs a body or looks, two pinch and pan.
  struct FreeTouch {
    struct Finger { i32 id = -1; f32 x = 0, y = 0, x0 = 0, y0 = 0; f64 t0 = 0; };
    Finger f[2];
    i32 count = 0;
    enum class Mode : u8 { none, look, orbit, pan, grab, pinch } mode = Mode::none;
    bool moved = false;
    game::ActorId actor = 0;
    f32 spread = 0;          // pinch: the distance between the fingers
    f32 mx = 0, my = 0;      // pinch: the midpoint between the fingers
    Vec3 pivot;              // orbit / pinch: the point the camera turns about and zooms to
    // After a pinch its point stays the orbit centre for the next one-finger orbit, as long as nothing
    // else moved the camera or changed the selection in between.
    bool kept = false;
    Vec3 kept_pivot;
    u32 kept_view = 0;
    Vec3 kept_position;
    f32 kept_yaw = 0, kept_pitch = 0;
    std::vector<game::ActorId> kept_selection;
    i32 gizmo = -1;          // the finger dragging a gizmo handle (it takes the mouse path)
    f64 last_tap = -1e9;     // a second tap soon after frames the selection
    f32 tap_x = 0, tap_y = 0;
  } free_touch_;
  bool free_touch_pointer(u32 type, i32 id, f32 x, f32 y, f64 time_ms);
  void grab_depth(Viewport& v, f32 factor);
  /// Running: takes the dynamic body under (x, y) with the mouse joint; false when there is none.
  bool grab_at(Viewport& v, u32 index, f32 x, f32 y);
  bool mouse_captured_ = false;
  /// The viewport whose camera drag holds the mouse locked (-1: none): as in Unreal, flying, panning,
  /// orbiting and dollying hide the pointer and turn on without end; it comes back where it was
  /// (navigation_lock, Studio::look).
  i32 nav_lock_view_ = -1;
  static bool navigation_drag(Drag d);
  bool navigation_lock(u32 index);
  void navigation_unlock();
  std::unordered_set<std::string> keys_;  // KeyboardEvent.code held
  u32 modifiers_ = 0;
  f32 look_dx_ = 0, look_dy_ = 0, play_zoom_ = 0;
  game::PlayInput pad_;                   // gamepad (standard mapping), from the page
  bool pad_connected_ = false, pad_start_ = false;
  u32 play_buttons_ = 0;                  // mouse buttons held while the game has the mouse
  f32 touch_look_x_ = 0, touch_look_y_ = 0;  // degrees this frame from touch look
  bool soldier_pawn() const;
  game::PlayInput touch_;                 // on-screen input sent by the page (gameInput command)
  game::InputArbiter input_;              // touch or mouse+keyboard (+ gamepad), the last used wins
  game::TouchControls touch_ctl_;         // engine-drawn touch sticks and buttons (Play on touch devices)
  game::PlayInput touch_ctl_in_;          // what the touch controls give this frame
  f32 safe_[4] = {0, 0, 0, 0};            // safe-area insets left, top, right, bottom (css px)
  /// Takes the mouse for Play (pointer lock), never on touch devices.
  void capture_play_pointer();
  /// Keeps the touch controls in step with the viewport, the possessed player and the device.
  void update_touch_controls(f32 dt);
  json::Value touch_json() const;
  f64 now_ = 0, last_frame_ = -1;
  f32 fps_ = 0;
  u64 revision_ = 1;
  u64 scene_revision_ = 0, synced_revision_ = ~0ull;
  u64 world_synced_ = ~0ull;              // scene revision the presentation (meshes for picking) shows
  /// Brings the presentation up to date now (commands that pick or measure right after an edit).
  void ensure_world_synced() {
    if (play_ == PlayState::editing && world_synced_ != scene_revision_) { world_->sync(level_); world_synced_ = scene_revision_; }
  }
  std::vector<LogLine> log_;
  std::vector<UiAction> ui_;
  std::unordered_map<u32, ViewCamera> bookmarks_;
  std::string status_text_;
  std::string outliner_filter_;
  std::unordered_set<std::string> collapsed_;  // outliner folders / actors ("f:Name" / "a:12")
  std::unordered_set<std::string> closed_sections_;  // details categories
  // overlay meshes
  u32 grid_mesh_ = 0;
  i64 grid_cell_x_ = 1 << 30, grid_cell_y_ = 1 << 30;
  f32 grid_level_ = -1;
  u32 selection_mesh_ = 0, icons_mesh_ = 0, debug_mesh_ = 0, joints_mesh_ = 0, bounds_mesh_ = 0, duck_mass_mesh_ = 0;
  Camera play_camera_;
  bool play_camera_valid_ = false;
  std::vector<u32> wireframe_meshes_;
  u64 overlay_key_ = 0, wireframe_key_ = 0;
  bool any_wireframe_ = false;
  u32 next_texture_ = 1;
  // audio
  std::unique_ptr<audio::Mixer> mixer_;
  std::unique_ptr<game::SoundBank> bank_;
  std::unique_ptr<game::GameAudio> game_audio_;
  audio::VoiceId preview_ = 0;
  std::string preview_ref_;               // waiting for its clip
  f32 preview_volume_ = 1, preview_pitch_ = 1;
  u64 audio_scene_ = ~0ull;
  void update_audio(const Camera& listener, f32 dt);
  // multiplayer
  struct LocalClient {
    std::unique_ptr<game::GameWorld> world;
    std::unique_ptr<net::Transport> transport;
    std::unique_ptr<game::NetGame> game;
    Camera camera;
    bool camera_valid = false;
  };
  NetPlaySettings net_play_;
  std::unique_ptr<net::LoopbackNetwork> hub_;
  std::unique_ptr<net::Transport> hub_server_;
  std::vector<LocalClient> clients_;      // client i shows in viewport i + 1
  std::unique_ptr<game::NetGame> net_;    // the main world's role (listen server or remote client)
  net::HostTransport host_transport_;
  bool net_remote_ = false;               // net_ talks over host_transport_
  f64 net_time_ = 0;
  void start_local_clients();
  void stop_net();
  void update_net(f32 dt, const game::PlayInput& in);
};

}  // namespace kern::studio
