// Kern Studio: the project the open level belongs to (kern/game/project.h, kern/docs/project.md) - its name, its
// levels and start level, its settings and the program's Blueprints. The program's Blueprints are edited in the
// logic editor like a level's (logicOpen {program}); the commands here change the project as a whole:
//
//   projectNew {name}                 a new project with one empty level, levels/start.klevel (opened)
//   projectOpen {text, levels}        a .kproject with its levels {path: text} - every one it names; its start
//                                     level opens (errors say where and why; nothing changes then)
//   projectSave -> {text, file}       the project as text and its file name; projectSaved when it is written
//   projectClasses -> {text, classes, declared, blueprints}   the program's Blueprints and the open level's as C++
//                                     classes - what tools/blueprint_cpp writes for the build (game::blueprint_classes),
//                                     as they are now, edits and all, for a module of classes; those the editor has a
//                                     class of already declared only (`declared` of `classes`): the page compiles the
//                                     rest and loads them into the editor (KernModule.loadClasses)
//   projectClassesInput -> {input}    what the page's compiler writes them from, off this thread (compile_worker.mjs): the
//                                     documents and the keys the editor has classes of, one JSON text
//   projectClassesState {state, of, missing, seconds, error}   the page's compilation of them: compiling, loaded, failed
//   classesCompiler {on}              the page compiles them (it has a compiler): the game's world in the viewport and
//                                     Play Project wait for the classes the editor has not (Studio::classes_missing)
//   projectSet {name, levels, startLevel, settings}   any of them (read like the file: the same checks; null: not named)
//   projectBlueprint {op: add|remove|rename|duplicate|move, name, to, library, folder}   a program Blueprint: added (in
//                                     a folder), removed, renamed, copied (to: the copy's name) or moved to a folder
//                                     ("" none) - as the Content Drawer's Blueprints show them
//   projectFolder {from, to}          a folder of program Blueprints renamed (or moved: "a/b" to "c/b"), with its
//                                     subfolders - every Blueprint in it, one step
//
// Every change is a step of the undo history (HistoryEntry::project).

#include <algorithm>
#include <cctype>

#include "kern/game/blueprint_classes.h"
#include "kern/game/demos.h"
#include "kern/studio/studio.h"

namespace kern::studio {

namespace {
json::Value ok_result(bool v = true) {
  json::Value r = json::Value::object();
  r.set("ok", v);
  return r;
}
json::Value fail_result(const std::string& text) {
  json::Value r = json::Value::object();
  r.set("ok", false);
  r.set("error", text);
  return r;
}
std::string file_name(const std::string& name) {
  std::string file = name.empty() ? "project" : name;
  for (char& ch : file)
    if (!std::isalnum(static_cast<unsigned char>(ch)) && ch != '-' && ch != '_') ch = '_';
  return file;
}
/// Which Blueprints use `name` as a library - of the project, and of the level ("" when none): a rename or a removal
/// would leave them without it.
std::string users_of(const game::Project& p, const game::Level& level, const std::string& name) {
  std::string users;
  for (const game::ProgramBlueprint& b : p.blueprints)
    if (b.name != name && b.logic.uses_library(name)) users += (users.empty() ? "" : ", ") + b.name;
  for (const game::Actor& a : level.actors)
    if (a.logic && a.logic->uses_library(name)) users += (users.empty() ? "" : ", ") + a.name + " (in the level)";
  return users;
}
}  // namespace

const game::Level& Studio::logic_level() const {
  if (!logic_program_) return level_;
  if (program_view_stale_) {
    program_view_ = game::Level{};
    program_view_.name = project_.name;
    for (std::size_t i = 0; i < project_.blueprints.size(); ++i) {
      game::Actor a;
      a.id = static_cast<ActorId>(i + 1);
      a.name = project_.blueprints[i].name;
      a.logic = project_.blueprints[i].logic;
      program_view_.actors.push_back(std::move(a));
    }
    program_view_.next_id = static_cast<ActorId>(project_.blueprints.size() + 1);
    program_view_stale_ = false;
  }
  return program_view_;
}

bool Studio::load_project_text(std::string_view text, const std::vector<std::pair<std::string, std::string>>& levels, std::string* error) {
  game::Project p;
  std::string why;
  auto refuse = [&](const std::string& w) {
    report("project: " + w, "error");
    if (error) *error = w;
    return false;
  };
  if (!game::from_text(text, p, &why)) return refuse(why);
  // (its levels, each given once - a level the project does not name is refused, one it names and that is not given too)
  std::string missing;
  for (const std::string& path : p.levels)
    if (std::none_of(levels.begin(), levels.end(), [&](const auto& l) { return l.first == path; })) missing += (missing.empty() ? "" : ", ") + path;
  if (!missing.empty()) return refuse("the project " + p.name + " opens with its levels - not given: " + missing);
  game::Level start;
  for (const auto& [path, level_text] : levels) {
    if (std::find(p.levels.begin(), p.levels.end(), path) == p.levels.end()) return refuse("the level " + path + " is none of the project " + p.name + "'s levels");
    if (std::any_of(p.level_texts.begin(), p.level_texts.end(), [&](const auto& l) { return l.first == path; })) return refuse("the level " + path + " is given twice");
    game::Level l;
    if (!game::from_text(level_text, l, &why)) return refuse(path + ": " + why);
    if (const std::vector<std::string> conflicts = game::library_conflicts(l, p); !conflicts.empty()) return refuse(path + ": " + conflicts.front());
    if (path == p.first_level()) start = std::move(l);
    p.level_texts.push_back({path, level_text});
  }
  if (p.levels.empty()) {   // (a project without levels: the open level stays - and its Blueprints' names count)
    if (const std::vector<std::string> conflicts = game::library_conflicts(level_, p); !conflicts.empty()) return refuse(conflicts.front());
    start = level_;
  }
  project_ = std::move(p);
  project_rev_ = project_saved_rev_ = next_project_rev_++;
  program_view_stale_ = true;
  if (logic_program_) logic_open_ = false;
  logic_program_ = false;
  project_start_name_ = start.name;
  load_level(std::move(start));  // its start level, a new history: its first step holds this project
  report("Opened project " + project_.name);
  return true;
}

json::Value Studio::project_json() const {
  json::Value o = json::Value::object();
  o.set("name", project_.name);
  o.set("dirty", project_dirty());
  json::Value levels = json::Value::array();
  for (const std::string& l : project_.levels) levels.push(l);
  o.set("levels", std::move(levels));
  o.set("startLevel", project_.first_level());
  o.set("settings", project_to_json(project_.settings));
  json::Value bps = json::Value::array();
  for (std::size_t i = 0; i < project_.blueprints.size(); ++i) {
    const game::ProgramBlueprint& b = project_.blueprints[i];
    json::Value x = json::Value::object();
    x.set("name", b.name);
    x.set("library", b.logic.library);
    x.set("implements", b.logic.implements);
    x.set("nodes", static_cast<u32>(b.logic.nodes.size()));
    x.set("functions", static_cast<u32>(b.logic.functions.size()));
    x.set("folder", b.folder);
    x.set("open", logic_open_ && logic_program_ && logic_owner_ == i + 1);
    bps.push(std::move(x));
  }
  o.set("blueprints", std::move(bps));
  o.set("playsGame", plays_project_game());
  return o;
}

json::Value Studio::project_command(const std::string& name, const json::Value& c) {
  auto str = [&](const char* k) -> std::string { return c[k].is_string() ? c[k].as_string() : std::string(); };
  if (!editable() && name != "projectSave" && name != "projectSaved" && name != "projectClasses" && name != "projectClassesState" && name != "classesCompiler" && name != "projectClassesInput") return fail_result("Stop playing to change the project");
  if (name == "projectNew") {
    game::Project p;
    if (!str("name").empty()) p.name = str("name");
    p.levels = {"levels/start.klevel"};
    p.start_level = p.levels.front();
    game::Level start = game::empty_level();
    start.name = "start";
    project_ = std::move(p);
    project_rev_ = next_project_rev_++;  // (not written yet: dirty)
    program_view_stale_ = true;
    if (logic_program_) logic_open_ = false;
    logic_program_ = false;
    project_start_name_ = start.name;
    load_level(std::move(start));
    report("New project: " + project_.name);
    return ok_result();
  }
  if (name == "projectOpen") {
    std::string error;
    std::vector<std::pair<std::string, std::string>> levels;
    if (const json::Value* l = c.find("levels")) {
      if (!l->is_object()) return fail_result("projectOpen: levels is an object - a level's path, its text");
      for (const auto& [path, text] : l->members()) {
        if (!text.is_string()) return fail_result("projectOpen: levels." + path + " is the level's text");
        levels.push_back({path, text.as_string()});
      }
    }
    if (!load_project_text(str("text"), levels, &error)) return fail_result(error);
    return ok_result();
  }
  if (name == "projectSave") {
    json::Value r = ok_result();
    r.set("text", project_text());
    r.set("file", file_name(project_.name) + ".kproject");
    return r;
  }
  if (name == "projectClasses") {
    // (as the build writes them for the program - kern/tools/project_sources.sh: the project's Blueprints with its level's,
    // the jobs of its Blueprints registered - from what the editor holds)
    const json::Value level = game::to_json(level_), project = game::to_json(project_);
    game::BlueprintClassesOf of;
    of.level = &level;
    of.level_path = (project_.first_level().empty() ? file_name(level_.name) + ".klevel" : project_.first_level());
    of.project = project_.blueprints.empty() ? nullptr : &project;
    of.jobs = true;
    // (for a module of classes loaded into the editor: the classes the editor has already only declared - they are
    // called where they are; what is compiled is a changed Blueprint and those that use it)
    of.loadable = true;
    of.declared = [](u64 key) { return logic::native_blueprint_registered(key); };
    const game::BlueprintClasses made = game::blueprint_classes(of);
    if (!made.error.empty()) return fail_result(made.error);
    json::Value r = ok_result();
    r.set("text", made.text);
    r.set("classes", made.classes);
    r.set("declared", made.declared);
    r.set("blueprints", static_cast<u32>(made.blueprints));
    return r;
  }
  if (name == "projectClassesInput") {
    // (what the page's compiler writes the classes from, off this thread - compile_worker.mjs, classes.wasm: the documents
    // as projectClasses reads them and the keys this editor has classes of; one JSON text, handed on as it is)
    json::Value in = json::Value::object();
    in.set("level", json::stringify(game::to_json(level_)));
    if (!project_.blueprints.empty()) in.set("project", json::stringify(game::to_json(project_)));
    in.set("levelPath", project_.first_level().empty() ? file_name(level_.name) + ".klevel" : project_.first_level());
    json::Value keys = json::Value::array();
    char hex[24];
    for (const u64 k : logic::native_blueprint_keys()) {
      std::snprintf(hex, sizeof hex, "%llx", static_cast<unsigned long long>(k));
      keys.push(std::string(hex));
    }
    in.set("declared", std::move(keys));
    json::Value r = ok_result();
    r.set("input", json::stringify(in));
    return r;
  }
  if (name == "classesCompiler") {   // (the page compiles the classes the editor has not: compileClasses in studio.mjs)
    compiles_classes_ = c["on"].is_bool() ? c["on"].as_bool() : true;
    return ok_result();
  }
  if (name == "projectClassesState") {
    // (the page's compilation of the classes the project's Blueprints have not: compileClasses in studio.mjs) - said in the
    // Output Log and the status bar, outside the viewport; one that failed is not tried again for that state of the project
    const std::string of = str("of"), state = str("state");
    std::string names;
    for (const json::Value& n : c["missing"].items()) names += (names.empty() ? "" : ", ") + (n.is_string() ? n.as_string() : std::string());
    if (state == "compiling") report("Compiling the classes of " + names + " (their C++, by LLVM in this page)");
    else if (state == "loaded") {
      const std::vector<std::string>& still = classes_missing();
      if (!still.empty() && of == classes_state()) {
        std::string left;
        for (const std::string& n : still) left += (left.empty() ? "" : ", ") + n;
        classes_failed_ = of;
        report("The classes are compiled, but " + left + " still has none - the editor's key of the Blueprint and its class's differ", "error");
      } else {
        char took[32];
        std::snprintf(took, sizeof took, "%.1f", c["seconds"].as_number());
        report("Compiled the classes of " + names + " in " + took + " s - they run now");
      }
    } else if (state == "failed") {
      if (of == classes_state()) classes_failed_ = of;
      play_after_classes_ = false;
      report("The classes of " + names + " could not be compiled: " + str("error"), "error");
    } else return fail_result("projectClassesState: state is compiling, loaded or failed");
    return ok_result();
  }
  if (name == "projectSaved") {
    project_saved_rev_ = project_rev_;
    report("Saved project " + project_.name);
    touch();
    return ok_result();
  }
  if (name == "projectSet") {
    // Read as the file is: the project with the given members replaced, through game::from_json - one set of checks.
    json::Value doc = game::to_json(project_);
    for (const char* k : {"name", "levels", "startLevel", "settings"})
      if (const json::Value* v = c.find(k)) {
        if (v->is_null()) doc.remove(k);  // (startLevel null: none named - the first level starts)
        else doc.set(k, *v);
      }
    game::Project p;
    std::string error;
    if (!game::from_json(doc, p, &error)) return fail_result(error);
    if (const std::vector<std::string> conflicts = game::library_conflicts(level_, p); !conflicts.empty()) return fail_result(conflicts.front());
    return ok_result(edit("Edit Project", [&](game::Level&) {
      project_ = std::move(p);
      program_view_stale_ = true;
      project_touched_ = true;
      return true;
    }));
  }
  if (name == "projectBlueprint") {
    const std::string op = str("op"), which = str("name"), to = str("to");
    game::ProgramBlueprint* b = project_.blueprint(which);
    auto taken = [&](const std::string& n) -> std::string {
      if (n.empty()) return "a program Blueprint needs a name";
      if (project_.blueprint(n)) return "the project has a Blueprint \"" + n + "\" already";
      for (const game::Actor& a : level_.actors)
        if (a.logic && a.name == n)
          return "the Blueprint " + n + " stands in the level (actor " + std::to_string(a.id) + ") - a name stands in one place only";
      return {};
    };
    if (op == "add") {
      if (const std::string why = taken(which); !why.empty()) return fail_result(why);
      const bool library = c["library"].as_bool(false);
      return ok_result(edit("Add Program Blueprint", [&](game::Level&) {
        game::ProgramBlueprint nb;
        nb.name = which;
        nb.logic.library = library;
        nb.folder = str("folder");
        project_.blueprints.push_back(std::move(nb));
        program_view_stale_ = true;
        project_touched_ = true;
        return true;
      }));
    }
    if (!b) return fail_result("the project has no Blueprint \"" + which + "\"");
    if (op == "rename") {
      if (const std::string why = taken(to); !why.empty()) return fail_result(why);
      if (const std::string users = users_of(project_, level_, which); !users.empty())
        return fail_result("the Blueprint " + which + " is a library of " + users + ": they name it - change them first");
      return ok_result(edit("Rename Program Blueprint", [&](game::Level&) {
        project_.blueprint(which)->name = to;
        program_view_stale_ = true;
        project_touched_ = true;
        return true;
      }));
    }
    if (op == "remove") {
      if (const std::string users = users_of(project_, level_, which); !users.empty())
        return fail_result("the Blueprint " + which + " is a library of " + users + ": they need it");
      std::size_t at = static_cast<std::size_t>(b - project_.blueprints.data());
      const bool done = edit("Remove Program Blueprint", [&](game::Level&) {
        project_.blueprints.erase(project_.blueprints.begin() + static_cast<std::ptrdiff_t>(at));
        program_view_stale_ = true;
        project_touched_ = true;
        return true;
      });
      if (done && logic_program_) {
        if (logic_owner_ == at + 1) logic_open_ = false, logic_program_ = false, logic_owner_ = 0;
        else if (logic_owner_ > at + 1) --logic_owner_;
      }
      return ok_result(done);
    }
    if (op == "duplicate") {
      if (const std::string why = taken(to); !why.empty()) return fail_result(why);
      if (b->key) return fail_result("the Blueprint " + which + " is built with its class - the project holds only what the program needs of it, not its logic: copy its source");
      const std::size_t at = static_cast<std::size_t>(b - project_.blueprints.data());
      return ok_result(edit("Duplicate Program Blueprint", [&](game::Level&) {
        game::ProgramBlueprint copy = project_.blueprints[at];
        copy.name = to;
        project_.blueprints.push_back(std::move(copy));   // (at the end: the open one keeps its place)
        program_view_stale_ = true;
        project_touched_ = true;
        return true;
      }));
    }
    if (op == "move") {
      if (!c["folder"].is_string()) return fail_result("projectBlueprint move: folder is the folder's name (\"\": none)");
      const std::string folder = str("folder");
      if (b->folder == folder) return ok_result();
      return ok_result(edit("Move Program Blueprint", [&](game::Level&) {
        project_.blueprint(which)->folder = folder;
        project_touched_ = true;
        return true;
      }));
    }
    return fail_result("projectBlueprint: op must be add, remove, rename, duplicate or move (not \"" + op + "\")");
  }
  if (name == "projectFolder") {
    const std::string from = str("from"), to = str("to");
    if (from.empty() || to.empty()) return fail_result("projectFolder: from and to are folders' names");
    if (to.front() == '/' || to.back() == '/' || to.find("//") != std::string::npos) return fail_result("projectFolder: \"" + to + "\" is no folder's name (a/b: b in a)");
    if (to == from) return ok_result();
    if (to.rfind(from + "/", 0) == 0) return fail_result("projectFolder: " + from + " cannot go into its own subfolder " + to);
    auto in_it = [&](const std::string& f) { return f == from || f.rfind(from + "/", 0) == 0; };
    if (std::none_of(project_.blueprints.begin(), project_.blueprints.end(), [&](const game::ProgramBlueprint& b) { return in_it(b.folder); }))
      return fail_result("projectFolder: no Blueprint is in the folder " + from);
    return ok_result(edit("Rename Folder", [&](game::Level&) {
      for (game::ProgramBlueprint& b : project_.blueprints)
        if (in_it(b.folder)) b.folder = to + b.folder.substr(from.size());
      project_touched_ = true;
      return true;
    }));
  }
  return fail_result("unknown command " + name);
}

}  // namespace kern::studio
