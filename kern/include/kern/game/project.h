// The project: a game as a whole (kern/docs/project.md) - its settings, its levels, the level it starts with and its
// program (the program's Blueprints and their libraries). One project per game, the file <name>.kproject
// ("format": "kern-project"); a level (kern/game/level.h) holds only its world.
//
//   { "format": "kern-project", "version": 1, "name": "My Game",
//     "settings": { "renderer": { ... }, "profiles": [{ "name": ..., "renderer": { ... } }], "heapReserveMb": 0 },   (kern/app/project.h)
//     "levels": ["levels/start.klevel"], "startLevel": "levels/start.klevel",
//     "blueprints": [ { "name": "MyGame", "logic": { ... } }, { "name": "Math", "folder": "Tools", "logic": { "library": true, ... } } ] }
//
// Where a Blueprint finds the libraries it uses (`uses`, by name): one of the program only in the project; one of a
// world first in its level, then in the project. A name that stands in the level and in the project is an error
// (library_conflicts) - neither wins.
#pragma once

#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "kern/app/project.h"
#include "kern/core/json.h"
#include "kern/logic/logic.h"

namespace kern::game {

struct Level;

/// A Blueprint of the program: it belongs to no world and runs in the program's runtime (kern/game/program.h).
struct ProgramBlueprint {
  std::string name;
  logic::Graph logic;
  /// Order in the editor, as an actor's folder in a level ("": none) - it means nothing to the engine; a tool that
  /// writes Blueprints (tools/cpp_to_blueprint.py) knows its own by it.
  std::string folder;
  /// A program built with its classes (tools/blueprint_cpp --shell, kern/tools/project_sources.sh): the key its class is
  /// registered under (logic::blueprint_key of its whole graph and its libraries, worked out where the class was
  /// written) - and `logic` is then its class_shell: what the program needs of it, not the bodies its class runs.
  /// 0: none - its graph is whole ("class" in its JSON, a key as hex digits).
  u64 key = 0;
};

struct Project {
  std::string name = "Untitled";
  ProjectSettings settings;                 // what the engine applies before the renderer starts (kern::run)
  std::vector<std::string> levels;          // the project's levels, paths relative to the project file
  std::string start_level;                  // one of `levels` ("": none named - the first, if any)
  std::vector<ProgramBlueprint> blueprints;  // the program's Blueprints and libraries, in their order
  /// The texts of its levels, by their paths (as `levels` names them): not part of the project file - who loads the
  /// project gives them (the build's embedded_project(), the editor from the files beside it). A world of the project
  /// starts one by its path (GameWorld::start_level).
  std::vector<std::pair<std::string, std::string>> level_texts;

  ProgramBlueprint* blueprint(std::string_view name);
  const ProgramBlueprint* blueprint(std::string_view name) const;
  /// The level the editor opens at Play and a program that chooses none starts: start_level, else the first.
  std::string first_level() const;
  /// The text of the level at `path` (level_texts); null when the project has no level of that path or its text was
  /// not given - `error` says which ("the project X has no level y.klevel - its levels: a.klevel, b.klevel").
  const std::string* level_text(std::string_view path, std::string* error = nullptr) const;
};

json::Value to_json(const Project& project);
std::string to_text(const Project& project, i32 indent = 2);
/// Reads a project. False - `error` says where and why ("blueprints[2] \"Menu\": ...") - for a document that is not
/// a project, a blueprint without a name or one whose name stands twice, a Blueprint that does not read, a level named
/// twice or a startLevel that is none of the levels. Unknown keys are ignored, missing ones take defaults.
bool from_json(const json::Value& doc, Project& out, std::string* error = nullptr);
bool from_text(std::string_view text, Project& out, std::string* error = nullptr);

/// The program's Blueprints of a project file ("blueprints": a list of {name, folder, class, logic}), as from_json reads
/// them: each read as a level's Blueprint is (logic::graph_from_level_json), the struct types a class's shell names by
/// name taken from their libraries, then given what it uses of the engine's libraries (logic::hold_engine). False:
/// `error` says where and why ("blueprints[2] \"Menu\": ..."), `out` stays as it was.
bool blueprints_from_json(const json::Value& blueprints, std::vector<ProgramBlueprint>& out, std::string* error = nullptr);
/// The Blueprints as the build of a program cooks them (kern/logic/cooked.h; tools/blueprint_cpp --cook): every field of
/// each as it is held once read - blueprints_from_cooked gives them back without JSON and without reading the engine's
/// libraries. They hold the marks of the engine's libraries they hold of.
std::string cook_blueprints(const std::vector<ProgramBlueprint>& blueprints);
/// The Blueprints cook_blueprints cooked. False - `error` says why - for bytes that are no cooked Blueprints (another
/// form, cut short, bytes after them) or that were cooked with other libraries of the engine than this engine has (the
/// library and both marks); `out` stays as it was.
bool blueprints_from_cooked(std::string_view bytes, std::vector<ProgramBlueprint>& out, std::string* error = nullptr);

/// The Blueprints a program Blueprint finds as libraries: the project's, by name.
logic::Blueprints program_blueprints(const Project& project);
/// The Blueprints a world's Blueprint finds as libraries: its level's (by the name of the actor that has it), then
/// the project's (null: the level's alone).
logic::Blueprints world_blueprints(const Level& level, const Project* project);
/// The Blueprints of a project's program and of one of its levels (project null: the level alone) that have no class in
/// this program yet (logic::native_blueprint_registered), by name - each worked out with the libraries a program
/// (program_blueprints) and a world (world_blueprints, the engine's with them) give it, as kern/game/program.cpp and
/// LogicWorld add them: what runs in the interpreter if they started now. A program Blueprint the program carries as its
/// class (ProgramBlueprint::key) has it. `state`: one number for exactly these Blueprints as they are - their names and
/// the keys of their graphs (logic::blueprint_key); 0 when none is missing. What a compilation of them is for: it stays
/// while one edits anything else, and is another once one of them changes.
std::vector<std::string> blueprints_without_class(const Project* project, const Level& level, u64* state = nullptr);
/// Why a Blueprint of a world may not have the functions it has: one of them is an export (Function::exported) -
/// exports belong to the program (kern/docs/project.md 4.): "" when none is. A level that holds one is refused when
/// it is read (with the place), and validate says so.
std::string world_export(const logic::Graph& graph);
/// The names that stand in the level (an actor with a Blueprint) and in the project, each with both places:
/// "the Blueprint Math stands in the level (actor 7) and in the project (blueprints[0]) - rename one". Empty: none.
std::vector<std::string> library_conflicts(const Level& level, const Project& project);

}  // namespace kern::game
