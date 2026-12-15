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

void Studio::say_tiers(game::Program& program) {
  logic::Runtime* rt = program.runtime();
  if (!rt) return;
  std::string without;
  u32 classes = 0, others = 0;
  for (const auto& i : rt->instances()) {
    if (!i) continue;
    if (i->native()) { ++classes; continue; }
    without += (others++ ? ", " : "") + i->name();
  }
  // (a program none of whose Blueprints runs as its class - every project the editor has no classes of - runs in the JIT
  // and the interpreter as a whole, as the C++ view says of each: nothing differs from the rest, nothing to say)
  if (!classes) without.clear();
  const std::string of = (program.project() ? program.project()->name : std::string()) + "\n";
  const std::string said = without.empty() ? std::string() : of + without;
  if (said == tiers_said_) return;
  const bool again = said.empty() && classes && tiers_said_.rfind(of, 0) == 0;   // (of this project it was said)
  tiers_said_ = said;
  if (!said.empty())
    report("Not as C++ classes here: " + without + " (changed, or using a changed Blueprint) - in the JIT or the interpreter, far slower. As classes: " +
               std::to_string(classes) + " of " + std::to_string(classes + others) + ".",
           "warn");
  else if (again)
    report("Every Blueprint of the program runs as its C++ class again");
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
  // A program Blueprint changed in the editor - or one that uses it - no longer runs as the class the editor was built
  // with: it runs in the interpreter, many times slower (SpawnCity's frames ten times as long, the editor at 1 fps with
  // them: Chris, 14.12.2026). The preview waits for this state rather than stall the editor; Play runs the game as it
  // is, and the next edit (an undo too) tries again.
  std::vector<std::string> native;
  if (ok)
    if (const logic::Runtime* rt = p->app.program.runtime())
      for (const auto& inst : rt->instances())
        if (inst->native()) native.push_back(inst->name());
  if (ok && preview_native_of_ == pr.name) {
    std::string lost;
    for (const std::string& n : preview_native_)
      if (std::find(native.begin(), native.end(), n) == native.end()) lost += (lost.empty() ? "" : ", ") + n;
    if (!lost.empty()) {
      p->runtime.stop();
      ok = false;
      why = "since the change " + lost + " runs in the interpreter, not as the class the editor was built with - many times slower; "
            "Play runs the game, an edit (or undo) shows it again";
    }
  }
  if (!ok) {
    preview_refused_ = state + "\n" + why;
    report("The game's world could not be shown: " + why, "warn");
    return false;
  }
  preview_native_ = std::move(native);
  preview_native_of_ = pr.name;
  world_->set_layers(layer::level_hidden);   // (its world is what the viewport shows - the level's meshes rest)
  say_tiers(p->app.program);
  preview_level_ = level;
  preview_scene_rev_ = scene_revision_;
  preview_project_rev_ = project_rev_;
  preview_changed_ms_ = -1;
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
    if (preview_changed_ms_ >= 0 && now_ms - preview_changed_ms_ > 1500) stop_world_preview();
  }
  if (!project_preview_ && !start_world_preview()) return;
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
  say_tiers(project_play_->app.program);   // (before the line that says how to stop: that one stays in sight)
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

bool Studio::project_key(std::string_view code, bool down, bool repeat) {
  if (!project_play_) return false;
  if (down && !repeat && code == "Escape") {
    stop_project();
    return true;
  }
  Key k = Key::unknown;
  if (key_of_code(code, k)) project_play_->runtime.engine().input().key(k, down);
  return true;   // (every key is the game's while it plays)
}

}  // namespace kern::studio
