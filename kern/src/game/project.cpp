// The project file (kern/game/project.h, kern/docs/project.md).
#include "kern/game/project.h"

#include "kern/game/level.h"
#include "kern/logic/engine_libraries.h"
#include <cstdio>
#include <cstdlib>

namespace kern::game {
namespace {
bool fail(std::string* error, std::string text) {
  if (error) *error = std::move(text);
  return false;
}
std::string place(std::size_t i, const std::string& name) {
  std::string s = "blueprints[" + std::to_string(i) + "]";
  if (!name.empty()) s += " \"" + name + "\"";
  return s;
}
}  // namespace

ProgramBlueprint* Project::blueprint(std::string_view name) {
  for (ProgramBlueprint& b : blueprints)
    if (b.name == name) return &b;
  return nullptr;
}
const ProgramBlueprint* Project::blueprint(std::string_view name) const {
  for (const ProgramBlueprint& b : blueprints)
    if (b.name == name) return &b;
  return nullptr;
}
std::string Project::first_level() const {
  if (!start_level.empty()) return start_level;
  return levels.empty() ? std::string() : levels.front();
}

const std::string* Project::level_text(std::string_view path, std::string* error) const {
  bool named = false;
  std::string all;
  for (const std::string& l : levels) {
    named |= l == path;
    all += (all.empty() ? "" : ", ") + l;
  }
  if (!named) {
    if (error) *error = "the project " + name + " has no level " + std::string(path) + " - its levels: " + (all.empty() ? "none" : all);
    return nullptr;
  }
  for (const auto& [p, text] : level_texts)
    if (p == path) return &text;
  if (error) *error = "the level " + std::string(path) + " of the project " + name + " was not loaded with it (Project::level_texts)";
  return nullptr;
}

json::Value to_json(const Project& p) {
  json::Value o = json::Value::object();
  o.set("format", "kern-project");
  o.set("version", 1);
  o.set("name", p.name);
  o.set("settings", project_to_json(p.settings));
  json::Value levels = json::Value::array();
  for (const std::string& l : p.levels) levels.push(l);
  o.set("levels", std::move(levels));
  if (!p.start_level.empty()) o.set("startLevel", p.start_level);
  json::Value bps = json::Value::array();
  for (const ProgramBlueprint& b : p.blueprints) {
    json::Value x = json::Value::object();
    x.set("name", b.name);
    if (!b.folder.empty()) x.set("folder", b.folder);
    if (b.key) {
      char hex[24];
      std::snprintf(hex, sizeof hex, "%016llx", static_cast<unsigned long long>(b.key));
      x.set("class", hex);
    }
    x.set("logic", logic::graph_to_level_json(b.logic));  // (without what it holds of the engine: kern/logic/engine_libraries.h)
    bps.push(std::move(x));
  }
  o.set("blueprints", std::move(bps));
  return o;
}

std::string to_text(const Project& p, i32 indent) { return json::stringify(to_json(p), indent) + "\n"; }

bool from_json(const json::Value& doc, Project& out, std::string* error) {
  if (!doc.is_object()) return fail(error, "a project must be a JSON object");
  if (doc["format"].as_string() != "kern-project") return fail(error, "format: not a Kern project (format must be \"kern-project\")");
  if (doc["version"].as_number(0) > 1) return fail(error, "version: the project was written by a newer Kern Studio");
  // (a key none of the project's: an error with the keys there are, kern/docs/app.md 2.)
  if (const std::string e = json::unknown_key(doc, {"format", "version", "name", "settings", "levels", "startLevel", "blueprints"}); !e.empty()) return fail(error, e);
  Project p;
  if (doc["name"].is_string()) p.name = doc["name"].as_string();
  if (const json::Value* s = doc.find("settings")) {
    std::string why;
    if (!project_from_json(*s, p.settings, &why)) return fail(error, why);
    // (a profile's world settings: keys of a level's "world" - the level's reader decides, kern/game/level.h overlay_world)
    for (std::size_t i = 0; i < p.settings.profiles.size(); ++i) {
      WorldSettings probe;
      if (!overlay_world(p.settings.profiles[i].world, probe, &why))
        return fail(error, "settings: profiles[" + std::to_string(i) + "] \"" + p.settings.profiles[i].name + "\".world: " + why);
    }
  }
  if (const json::Value* ls = doc.find("levels")) {
    if (!ls->is_array()) return fail(error, "levels: must be a list of paths");
    for (std::size_t i = 0; i < ls->size(); ++i) {
      const json::Value& l = (*ls)[i];
      const std::string at = "levels[" + std::to_string(i) + "]";
      if (!l.is_string() || l.as_string().empty()) return fail(error, at + ": must be the path of a level");
      for (std::size_t j = 0; j < p.levels.size(); ++j)
        if (p.levels[j] == l.as_string()) return fail(error, at + " \"" + l.as_string() + "\": named twice (also levels[" + std::to_string(j) + "])");
      p.levels.push_back(l.as_string());
    }
  }
  if (const json::Value* s = doc.find("startLevel")) {
    if (!s->is_string()) return fail(error, "startLevel: must be the path of one of the levels");
    p.start_level = s->as_string();
    bool known = false;
    for (const std::string& l : p.levels) known |= l == p.start_level;
    if (!known) return fail(error, "startLevel \"" + p.start_level + "\": is none of the project's levels");
  }
  if (const json::Value* bs = doc.find("blueprints"))
    if (!blueprints_from_json(*bs, p.blueprints, error)) return false;
  out = std::move(p);
  return true;
}

bool from_text(std::string_view text, Project& out, std::string* error) {
  json::Value v;
  if (!json::parse(text, v)) return fail(error, "the project is not JSON");
  return from_json(v, out, error);
}

logic::Blueprints program_blueprints(const Project& project) {
  return [&project](std::string_view name) -> const logic::Graph* {
    const ProgramBlueprint* b = project.blueprint(name);
    return b ? &b->logic : nullptr;
  };
}

std::vector<std::string> blueprints_without_class(const Project* project, const Level& level, u64* state) {
  std::vector<std::string> without;
  u64 all = 0;
  auto miss = [&](const std::string& name, u64 key) {
    without.push_back(name);
    all = hash_bytes(&key, sizeof key, hash_bytes(name.data(), name.size(), all ? all : 1469598103934665603ull));
  };
  if (project) {
    logic::BlueprintKeys keys;
    for (const ProgramBlueprint& b : project->blueprints)
      if (b.key) keys[b.name] = b.key;
    const logic::Blueprints program = program_blueprints(*project);
    for (const ProgramBlueprint& b : project->blueprints) {
      if (b.logic.empty()) continue;
      const u64 key = b.key ? b.key : logic::blueprint_key(b.logic, program, &keys);
      if (!logic::native_blueprint_registered(key)) miss(b.name, key);
    }
  }
  logic::BlueprintKeys keys;
  if (project)
    for (const ProgramBlueprint& b : project->blueprints) {
      bool level_has = false;
      for (const Actor& a : level.actors) level_has = level_has || a.name == b.name;
      if (b.key && !level_has) keys[b.name] = b.key;
    }
  const logic::Blueprints world = logic::with_engine(world_blueprints(level, project));
  if (!level.logic.empty())
    if (const u64 key = logic::blueprint_key(level.logic, world, &keys); !logic::native_blueprint_registered(key)) miss("Level", key);
  for (const Actor& a : level.actors)
    if (a.logic && !a.logic->empty())
      if (const u64 key = logic::blueprint_key(*a.logic, world, &keys); !logic::native_blueprint_registered(key)) miss(a.name, key);
  if (state) *state = without.empty() ? 0 : all ? all : 1;
  return without;
}

logic::Blueprints world_blueprints(const Level& level, const Project* project) {
  return [&level, project](std::string_view name) -> const logic::Graph* {
    for (const Actor& a : level.actors)
      if (a.logic && a.name == name) return &*a.logic;
    if (project)
      if (const ProgramBlueprint* b = project->blueprint(name)) return &b->logic;
    return nullptr;
  };
}

std::vector<std::string> library_conflicts(const Level& level, const Project& project) {
  std::vector<std::string> out;
  for (std::size_t i = 0; i < project.blueprints.size(); ++i)
    for (const Actor& a : level.actors)
      if (a.logic && a.name == project.blueprints[i].name) {
        out.push_back("the Blueprint " + a.name + " stands in the level (actor " + std::to_string(a.id) + ") and in the project (" +
                      place(i, "") + ") - rename one");
        break;
      }
  return out;
}

}  // namespace kern::game
