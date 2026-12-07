// The program's Blueprints of a project file (kern/game/project.h): read from its JSON, cooked by the build, read back.
#include "kern/game/project.h"

#include <algorithm>
#include <cstdlib>

#include "kern/logic/cooked.h"
#include "kern/logic/engine_libraries.h"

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
logic::Blueprints by_name(const std::vector<ProgramBlueprint>& bps) {
  return [&bps](std::string_view name) -> const logic::Graph* {
    for (const ProgramBlueprint& b : bps)
      if (b.name == name) return &b.logic;
    return nullptr;
  };
}
// (what the cooked bytes begin with: the version of their form - bytes of another are refused, never read half)
constexpr std::string_view kCooked = "kern-cooked-blueprints 1\n";
}  // namespace

bool blueprints_from_json(const json::Value& bs, std::vector<ProgramBlueprint>& out, std::string* error) {
  if (!bs.is_array()) return fail(error, "blueprints: must be a list");
  std::vector<ProgramBlueprint> read;
  for (std::size_t i = 0; i < bs.size(); ++i) {
    const json::Value& b = bs[i];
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
    for (std::size_t j = 0; j < read.size(); ++j)
      if (read[j].name == bp.name)
        return fail(error, place(i, bp.name) + ": the name stands twice (also blueprints[" + std::to_string(j) + "])");
    std::string why;
    if (!b["logic"].is_object()) return fail(error, place(i, bp.name) + ": has no logic (its Blueprint)");
    if (!logic::graph_from_level_json(b["logic"], bp.logic, &why)) return fail(error, place(i, bp.name) + ": " + why);
    read.push_back(std::move(bp));
  }
  // (a class's shell names the types of its libraries only - logic::StructType::by_name -: each is the library's own,
  // taken from it here)
  for (std::size_t i = 0; i < read.size(); ++i)
    for (logic::StructType& st : read[i].logic.structs) {
      if (!st.by_name) continue;
      const logic::StructType* own = nullptr;
      for (const ProgramBlueprint& l : read)
        if (l.name == st.from) own = l.logic.structure(st.name);
      if (!own || !own->from.empty() || own->by_name)
        return fail(error, place(i, read[i].name) + ": the struct " + st.name + " of the library " + st.from + " - the project has no such library, or it does not declare it");
      const std::string from = st.from;
      st = *own;
      st.from = from;
    }
  // (each is given what it uses of the engine's libraries, as a level's Blueprints are)
  for (std::size_t i = 0; i < read.size(); ++i) {
    std::string why;
    if (!logic::hold_engine(read[i].logic, by_name(read), &why)) return fail(error, place(i, read[i].name) + ": " + why);
  }
  out = std::move(read);
  return true;
}

std::string cook_blueprints(const std::vector<ProgramBlueprint>& bps) {
  std::string out(kCooked);
  // (the marks of the engine's libraries they hold of: what they were cooked with - kern/logic/engine_libraries.h)
  std::vector<std::string> engine;
  for (const ProgramBlueprint& b : bps)
    for (const std::string& u : b.logic.uses)
      if (!logic::engine_library_mark(u).empty() && std::find(engine.begin(), engine.end(), u) == engine.end()) engine.push_back(u);
  logic::cook_number(engine.size(), out);
  for (const std::string& name : engine) {
    logic::cook_text(name, out);
    logic::cook_text(logic::engine_library_mark(name), out);
  }
  logic::cook_number(bps.size(), out);
  for (const ProgramBlueprint& b : bps) {
    logic::cook_text(b.name, out);
    logic::cook_text(b.folder, out);
    logic::cook_number(b.key, out);
    logic::cook_graph(b.logic, out);
  }
  return out;
}

bool blueprints_from_cooked(std::string_view bytes, std::vector<ProgramBlueprint>& out, std::string* error) {
  if (bytes.substr(0, kCooked.size()) != kCooked) return fail(error, "the cooked Blueprints: not of this engine's form (kern-cooked-blueprints 1)");
  logic::CookedReader in(bytes.substr(kCooked.size()));
  for (u32 n = in.count(), k = 0; in.ok() && k < n; ++k) {
    const std::string name = in.text(), mark = in.text();
    const std::string now = logic::engine_library_mark(name);
    if (in.ok() && now != mark)
      return fail(error, "the cooked Blueprints hold the engine's library " + name + " as " + mark + ", the engine has " + (now.empty() ? std::string("no such library") : now) + " - cook them again (tools/blueprint_cpp --cook)");
  }
  std::vector<ProgramBlueprint> read(in.count());
  for (ProgramBlueprint& b : read) {
    b.name = in.text();
    b.folder = in.text();
    b.key = in.number();
    if (!logic::read_cooked_graph(in, b.logic)) break;
  }
  if (!in.ok() || !in.done()) return fail(error, "the cooked Blueprints do not read: cut short, or bytes after them");
  out = std::move(read);
  return true;
}

}  // namespace kern::game
