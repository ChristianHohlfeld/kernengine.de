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
  if (const json::Value* bs = doc.find("blueprints")) {
    if (!bs->is_array()) return fail(error, "blueprints: must be a list");
    for (std::size_t i = 0; i < bs->size(); ++i) {
      const json::Value& b = (*bs)[i];
      if (!b.is_object()) return fail(error, place(i, "") + ": must be an object {name, logic}");
      ProgramBlueprint bp;
      bp.name = b["name"].is_string() ? b["name"].as_string() : std::string();
      if (bp.name.empty()) return fail(error, place(i, "") + ": has no name");
      if (logic::is_engine_library(bp.name))
        return fail(error, place(i, bp.name) + ": is called like the engine's library " + bp.name + " - the engine's libraries are the engine's, a project does not hold them");
      if (const json::Value* f = b.find("folder")) {
        if (!f->is_string()) return fail(error, place(i, bp.name) + ": folder: must be a name (a text)");
        bp.folder = f->as_string();
      }
      if (const json::Value* c = b.find("class")) {
        const std::string hex = c->is_string() ? c->as_string() : std::string();
        char* end = nullptr;
        bp.key = hex.size() == 16 ? std::strtoull(hex.c_str(), &end, 16) : 0;
        if (!bp.key || !end || *end) return fail(error, place(i, bp.name) + ": class: the key of its class - 16 hex digits, not 0 (tools/blueprint_cpp --shell)");
      }
      if (const std::string e = json::unknown_key(b, {"name", "folder", "class", "logic"}); !e.empty()) return fail(error, place(i, bp.name) + ": " + e);
      for (std::size_t j = 0; j < p.blueprints.size(); ++j)
        if (p.blueprints[j].name == bp.name)
          return fail(error, place(i, bp.name) + ": the name stands twice (also blueprints[" + std::to_string(j) + "])");
      std::string why;
      if (!b["logic"].is_object()) return fail(error, place(i, bp.name) + ": has no logic (its Blueprint)");
      if (!logic::graph_from_level_json(b["logic"], bp.logic, &why)) return fail(error, place(i, bp.name) + ": " + why);
      p.blueprints.push_back(std::move(bp));
    }
    // (a class's shell names the types of its libraries only - logic::StructType::by_name -: each is the library's own,
    // taken from it here)
    for (std::size_t i = 0; i < p.blueprints.size(); ++i)
      for (logic::StructType& st : p.blueprints[i].logic.structs) {
        if (!st.by_name) continue;
        const logic::StructType* own = nullptr;
        for (const ProgramBlueprint& l : p.blueprints)
          if (l.name == st.from) own = l.logic.structure(st.name);
        if (!own || !own->from.empty() || own->by_name)
          return fail(error, place(i, p.blueprints[i].name) + ": the struct " + st.name + " of the library " + st.from + " - the project has no such library, or it does not declare it");
        const std::string from = st.from;
        st = *own;
        st.from = from;
      }
    // (each is given what it uses of the engine's libraries, as a level's Blueprints are)
    for (std::size_t i = 0; i < p.blueprints.size(); ++i) {
      std::string why;
      if (!logic::hold_engine(p.blueprints[i].logic, program_blueprints(p), &why)) return fail(error, place(i, p.blueprints[i].name) + ": " + why);
    }
  }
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
