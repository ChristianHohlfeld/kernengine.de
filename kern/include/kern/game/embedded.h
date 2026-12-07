// The project a game carries: its project file and its levels as the build embedded them (kern/tools/embed_project.py
// writes the source that defines embedded_project_text, embedded_project_cooked and embedded_level, from the project
// file and the levels it names - kern/docs/project.md). A program built without that source does not call them. A
// program built with its Blueprints as their classes carries those cooked (kern/tools/project_sources.sh: tools/
// blueprint_cpp --cook): it reads them without JSON and without the engine's libraries (blueprints_from_cooked).
//
//   int kern_main() { return kern::run(kern::game::embedded_project()); }   // (kern/game/program.h)
#pragma once

#include <string_view>

#include "kern/core/base.h"
#include "kern/game/project.h"

namespace kern::game {

/// The text of the embedded project file - without its Blueprints where the build cooked them (embedded_project_cooked).
std::string_view embedded_project_text();
/// The project's Blueprints as the build cooked them (cook_blueprints); empty: it did not - they stand in the text.
std::string_view embedded_project_cooked();
/// The text of the embedded level of that path (as the project's "levels" name it); empty: the project has none of
/// that path.
std::string_view embedded_level(std::string_view path);

/// Reads the embedded project: its file, its Blueprints - cooked, if the build cooked them -, the texts of its levels.
/// False: `error` says why (a fault of the build).
inline bool read_embedded_project(Project& out, std::string* error = nullptr) {
  Project p;
  if (!from_text(embedded_project_text(), p, error)) return false;
  if (const std::string_view cooked = embedded_project_cooked(); !cooked.empty()) {
    if (!p.blueprints.empty()) {
      if (error) *error = "the project's Blueprints stand in its text and are cooked too - the build embeds them once";
      return false;
    }
    if (!blueprints_from_cooked(cooked, p.blueprints, error)) return false;
  }
  for (const std::string& path : p.levels) p.level_texts.push_back({path, std::string(embedded_level(path))});   // (its levels, embedded with it)
  out = std::move(p);
  return true;
}

/// The embedded project, read once. The build checked it (embed_project.py); one that does not read is a fault of
/// the build: it is reported with the reason (kern::fail), and the project is then empty - it starts no program.
inline const Project& embedded_project() {
  static const Project project = [] {
    Project p;
    std::string error;
    if (!read_embedded_project(p, &error)) {
      fail("the embedded project: %s", error.c_str());
      p = Project{};
    }
    return p;
  }();
  return project;
}

}  // namespace kern::game
