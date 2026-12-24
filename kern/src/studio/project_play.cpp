// Play Project in the editor (docs/studio.md "Play Project", Studio::play_project): the project's program as the game
// runs it - game::ProgramApp on an app runtime (kern/app/runtime.h) of the editor's renderer, in the editor's host.
#include <algorithm>
#include "project_play.h"

#include <string>

#include "kern/core/base.h"
#include "kern/game/level.h"
#include "kern/input/actions.h"
#include "kern/logic/logic.h"

namespace kern::studio {

void StudioAppHost::pointer_lock(bool lock) {
  if (preview) return;   // (the preview is looked at, not played: the pointer stays the editor's)
  // (the editor's own capture of the active viewport: its page locks the pointer there and releases it)
  json::Value a = json::Value::object();
  a.set("action", lock ? "capturePointer" : "releasePointer");
  a.set("viewport", studio_.active_view_);
  studio_.push_ui(std::move(a));
}

void StudioAppHost::widgets(std::string_view json) {
  widgets_ = std::string(json);   // (Studio::status - the page reads it every frame)
}

Engine* Studio::project_engine() { return project_play_ ? &project_play_->runtime.engine() : nullptr; }
game::Program* Studio::project_program() { return project_play_ ? &project_play_->app.program : nullptr; }
game::Program* Studio::preview_program() { return project_preview_ ? &project_preview_->app.program : nullptr; }

const std::vector<std::string>& Studio::classes_missing() {
  if (!compiles_classes_) {
    classes_missing_.clear();
    classes_of_.clear();
    classes_keys_ = 0;
    return classes_missing_;
  }
  // (worked out again when the project, the scene or the classes in the program changed - not every frame)
  const std::string of = std::to_string(project_rev_) + " " + std::to_string(scene_revision_) + " " + std::to_string(logic::native_blueprint_count());
  if (of != classes_of_) {
    classes_of_ = of;
    const u64 before = classes_keys_;
    classes_missing_ = game::blueprints_without_class(&project_, level_, &classes_keys_);
    if (classes_keys_ != before) classes_attempt_ = 0;   // (other Blueprints, or these changed: their first attempt)
  }
  return classes_missing_;
}

std::string Studio::classes_state() {
  classes_missing();
  char text[40];
  std::snprintf(text, sizeof text, "%016llx.%u", static_cast<unsigned long long>(classes_keys_), classes_attempt_);
  return text;
}

bool Studio::start_world_preview() {
  // the project as it is now, its start level the open one - as Play Project takes it
  game::Project pr = project_;
  const std::string open = pr.first_level();
  const std::string level = game::to_text(level_);
  for (auto& [path, text] : pr.level_texts)
    if (path == open) text = level;
  const std::string state = std::to_string(project_rev_) + "\n" + level;
  if (preview_refused_.rfind(state + "\n", 0) == 0) return false;   // (refused for this state: an edit tries again)
  auto p = std::make_unique<ProjectPlay>(*this, *r_);
  p->host.preview = true;
  std::string why;
  p->app.project = pr;
  bool ok = p->app.program.start(pr, &why);
  if (ok) {
    p->runtime.give(p->app, pr.settings);
    const Viewport& v = views_[active_view_];
    p->runtime.set_view({v.rect.x, v.rect.y, v.rect.w, v.rect.h}, layer::scene);
    ok = p->runtime.start(r_->width(), r_->height());
    if (!ok) { why = last_error(); p->runtime.stop(); }
  }
  if (!ok) {
    preview_refused_ = state + "\n" + why;
    report("The game's world could not be shown: " + why, "warn");
    return false;
  }
  world_->set_layers(layer::level_hidden);   // (its world is what the viewport shows - the level's meshes rest)
  preview_level_ = level;
  preview_scene_rev_ = scene_revision_;
  preview_project_rev_ = project_rev_;
  preview_changed_ms_ = -1;
  preview_started_ms_ = now_;
  project_preview_ = std::move(p);
  return true;
}

void Studio::stop_world_preview() {
  if (!project_preview_) return;
  project_preview_->runtime.stop();   // (App::stop, the program ends: its worlds and meshes with it)
  project_preview_.reset();
  world_->set_layers(layer::scene);
}

void Studio::update_world_preview(f64 now_ms) {
  if (play_after_classes_ && play_ == PlayState::editing && !project_play_ && classes_missing().empty()) {
    const AfterClasses asked = *play_after_classes_;
    play_after_classes_.reset();
    if (asked.project) play_project();
    else if (play(asked.mode, asked.level) && !asked.move.empty() && play_ != PlayState::editing) {
      if (const std::string why = level_duck_plays(asked.move); !why.empty()) report(why, "error");
    }
    return;
  }
  if (play_ != PlayState::editing || project_play_ || net_ || trainer_open() || !plays_project_game()) {
    stop_world_preview();
    return;
  }
  if (project_preview_) {
    // an edit of the level or the project: the game's world anew, once the edits pause (not a city per keystroke)
    if (scene_revision_ != preview_scene_rev_) {
      preview_scene_rev_ = scene_revision_;
      if (game::to_text(level_) != preview_level_) preview_changed_ms_ = now_ms;
    }
    if (project_rev_ != preview_project_rev_) {
      preview_project_rev_ = project_rev_;
      preview_changed_ms_ = now_ms;
    }
    // (and once the classes of what changed are in: until then the world stays as it was - classes_missing)
    if (preview_changed_ms_ >= 0 && now_ms - preview_changed_ms_ > 1500 && classes_missing().empty()) stop_world_preview();
  }
  if (!project_preview_ && (!classes_missing().empty() || !start_world_preview())) return;
  ProjectPlay& p = *project_preview_;
  const Viewport& v = views_[active_view_];
  p.runtime.set_view({v.rect.x, v.rect.y, v.rect.w, v.rect.h}, layer::scene);
  const bool running = p.runtime.update(now_ms);
  for (const std::string& s : p.app.program.said())
    if (s.rfind("error: ", 0) == 0) report(s, "error");
  if (!running) stop_world_preview();
}

bool Studio::plays_project_game() const {
  if (project_.levels.empty() || level_.name != project_start_name_) return false;
  return std::any_of(project_.blueprints.begin(), project_.blueprints.end(),
                     [](const game::ProgramBlueprint& b) { return b.logic.implements == "App"; });
}

bool Studio::play_project(std::string* error) {
  auto refuse = [&](const std::string& why) {
    report("Play Project: " + why, "error");
    if (error) *error = why;
    return false;
  };
  if (project_play_) return true;
  if (trainer_open()) return refuse("the Lehrer's stage is open - close it first");
  if (play_ != PlayState::editing) return refuse("Play or Simulate runs - stop it first (Esc)");
  // (its Blueprints run as their classes, never in the interpreter: those the page still compiles first - it starts then)
  if (const std::vector<std::string>& missing = classes_missing(); !missing.empty()) {
    std::string names;
    for (const std::string& n : missing) names += (names.empty() ? "" : ", ") + n;
    if (classes_failed_ == classes_state()) ++classes_attempt_;   // (asked again: compiled again - the log said why it failed)
    play_after_classes_ = AfterClasses{true, game::SimMode::play, false, {}};
    report("Play Project starts once the classes of " + names + " are compiled");
    return true;
  }
  play_after_classes_.reset();
  stop_world_preview();   // (one App of the project at a time: the played one)
  end_gizmo(false);
  for (auto& v : views_) end_drag(v);
  // the project as it is now: the open level (its start level) with the edits not saved yet
  game::Project pr = project_;
  const std::string open = pr.first_level();
  for (auto& [path, text] : pr.level_texts)
    if (path == open) text = game::to_text(level_);
  auto play = std::make_unique<ProjectPlay>(*this, *r_);
  std::string why;
  play->app.project = pr;
  if (!play->app.program.start(pr, &why)) return refuse(why);
  for (const std::string& s : play->app.program.said()) report(s, s.rfind("error: ", 0) == 0 ? "error" : "info");
  play->runtime.give(play->app, pr.settings);
  if (mixer_->ready()) play->runtime.audio_init(mixer_->sample_rate());   // (the App's mixer at the rate the editor is heard at)
  const Viewport& v = views_[active_view_];
  play->runtime.set_view({v.rect.x, v.rect.y, v.rect.w, v.rect.h}, layer::scene);
  // the editor's scene off: the App's worlds are what the viewport shows
  world_->sync(game::Level{});
  keys_.clear();
  project_play_ = std::move(play);
  if (!project_play_->runtime.start(r_->width(), r_->height())) {
    why = last_error();
    for (const std::string& s : project_play_->app.program.said()) report(s, s.rfind("error: ", 0) == 0 ? "error" : "info");
    stop_project();
    return refuse(why);
  }
  report("Playing the project " + pr.name + " - Esc stops");
  touch();
  return true;
}

void Studio::frame_project(f64 now_ms, f32) {
  ProjectPlay& p = *project_play_;
  const Viewport& v = views_[active_view_];
  p.runtime.set_view({v.rect.x, v.rect.y, v.rect.w, v.rect.h}, layer::scene);
  const bool drawn = p.runtime.frame(now_ms, false);
  for (const std::string& s : p.app.program.said()) report(s, s.rfind("error: ", 0) == 0 ? "error" : "info");
  if (!drawn && !p.runtime.running()) stop_project();
}

void Studio::stop_project() {
  if (!project_play_) return;
  project_play_->runtime.stop();   // (App::stop, then the program ends: its worlds with it)
  project_play_.reset();
  keys_.clear();
  mouse_captured_ = false;
  json::Value a = json::Value::object();
  a.set("action", "releasePointer");
  push_ui(std::move(a));
  // the editor's scene again
  ++scene_revision_;
  synced_revision_ = ~0ull;
  world_synced_ = ~0ull;
  report("Stopped the project - back to editing");
  touch();
}

namespace {
enum ProjectPointer : u32 { kDown = 0, kMove = 1, kUp = 2, kCancel = 3, kWheel = 4 };
constexpr u32 kShift = 1;
}  // namespace

// The mouse while the project plays, as in Unreal's Play In Editor: the game draws into the active viewport and
// has its mouse - position and movement in the game's drawing-buffer pixels, the buttons, the wheel. A click
// into the viewport captures the mouse (the page's pointer lock: hidden, without the screen's edge), and the game
// sees that click too; Escape stops playing, Shift+F1 gives the mouse back while it plays (project_key).
json::Value Studio::project_pointer(u32 index, u32 type, f32 x, f32 y, i32 buttons, f32 wheel_delta) {
  json::Value result = json::Value::object();
  if (index != active_view_) return result;   // (the game plays in the active viewport alone)
  Viewport& v = views_[index];
  Input& in = project_play_->runtime.engine().input();
  const f32 s = v.css_width > 0 ? v.rect.w / v.css_width : v.dpr;   // drawing-buffer pixels per css pixel
  in.set_pixel_ratio(s);
  const Vec2 at{x * s, y * s};
  switch (type) {
    case kDown:
      if (!input_.touch() && !mouse_captured_) {
        mouse_captured_ = true;
        json::Value a = json::Value::object();
        a.set("action", "capturePointer");
        a.set("viewport", index);
        push_ui(std::move(a));
      }
      in.pointer_move(at, {});
      in.pointer_buttons(static_cast<u32>(buttons));
      break;
    case kMove:
      in.pointer_move(at, {(x - v.x) * s, (y - v.y) * s});
      in.pointer_buttons(static_cast<u32>(buttons));
      break;
    case kUp: in.pointer_buttons(static_cast<u32>(buttons)); break;
    case kCancel: in.pointer_buttons(0); break;
    case kWheel: in.add_wheel(wheel_delta); break;
    default: break;
  }
  v.x = x;
  v.y = y;
  result.set("capture", true);
  return result;
}

// A finger on the active viewport while the project's game plays (the page: css pixels of the viewport) - the game's,
// in its Input (Input::touch_at, drawing-buffer pixels as its pointer), with the screen's safe area. The game lays its
// controls out and reads them itself; what it shows of them comes back through the host (StudioAppHost::touch_controls).
bool Studio::project_touch(u32 type, i32 id, f32 x, f32 y) {
  const Viewport& v = views_[active_view_];
  Input& in = project_play_->runtime.engine().input();
  const f32 s = v.css_width > 0 ? v.rect.w / v.css_width : v.dpr;
  in.set_pixel_ratio(s);
  in.set_safe_area({safe_[0], safe_[1], safe_[2], safe_[3]});
  in.touch(id, type >= 2 ? 2 : static_cast<i32>(type), {x * s, y * s});
  return true;
}

// No finger is left on the glass, or the page is hidden: each one the game still holds is lifted where it was.
void Studio::project_touch_release() {
  if (!project_play_) return;
  Input& in = project_play_->runtime.engine().input();
  for (u32 i = 0; i < kMaxTouches; ++i)
    if (const Touch t = in.touch_at(i); t.id >= 0) in.touch(t.id, 2, t.position);
}

// The locked mouse's movement (the page: css pixels) - the game's, in its pixels.
void Studio::project_look(f32 dx, f32 dy) {
  Input& in = project_play_->runtime.engine().input();
  const f32 s = in.pixel_ratio();
  in.pointer_move(in.pointer(), {dx * s, dy * s});
}

void Studio::project_pointer_locked(bool locked) {
  if (project_play_) project_play_->runtime.engine().input().set_pointer_locked(locked);
}

bool Studio::project_key(std::string_view code, bool down, bool repeat) {
  if (!project_play_) return false;
  if (down && !repeat && code == "Escape") {
    stop_project();
    return true;
  }
  // Shift+F1 (Unreal): the mouse back to the editor while the game plays on; a click into the viewport takes it again.
  if (down && !repeat && code == "F1" && (modifiers_ & kShift)) {
    mouse_captured_ = false;
    json::Value a = json::Value::object();
    a.set("action", "releasePointer");
    push_ui(std::move(a));
    return true;
  }
  // F11 is the editor's while the game plays, as in Unreal (fullscreen).
  if (down && !repeat && code == "F11") {
    json::Value a = json::Value::object();
    a.set("action", "fullscreen");
    push_ui(std::move(a));
    return true;
  }
  Key k = Key::unknown;
  if (key_of_code(code, k)) project_play_->runtime.engine().input().key(k, down);
  return true;   // (every key is the game's while it plays)
}

}  // namespace kern::studio
