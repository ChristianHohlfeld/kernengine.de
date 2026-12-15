// The Blueprints of a level - and of its project, the program's - as C++ classes: the text a program compiles to run
// them compiled (kern/docs/blueprint_cpp.md). For every Blueprint that a C++ compiler can run as it stands
// (logic::native_ready), its C++ text exactly as logic::to_cpp writes it, and the glue that makes the class reachable by
// name and registers it under the key of its graph and its libraries (logic::native_glue, logic::blueprint_key).
//
// One place writes it, wherever it is written: tools/blueprint_cpp (the build: kern/tools/project_sources.sh, a game's
// classes, the editor's example projects) and Kern Studio (a Blueprint changed in the editor, compiled there and loaded
// into it - KernModule.loadClasses). The same documents give the same text.
#pragma once

#include <functional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "kern/core/json.h"

namespace kern::game {

/// What blueprint_classes writes the classes of.
struct BlueprintClassesOf {
  const json::Value* level = nullptr;     // the level (its graph and its actors' Blueprints)
  std::string level_path;                 // where it was read: what the text says it was generated from, and errors
  const json::Value* project = nullptr;   // its project: the program's Blueprints too (null: none)
  /// The project is the program: the jobs of its Blueprints (Function::job, KERN_JOB_AS) are registered with the engine.
  bool jobs = false;
  /// Only these actors' Blueprints and the libraries they use, as classes without glue, named in `blueprints` (--classes).
  bool classes_only = false;
  std::set<std::string> only;
  /// The Blueprints the program calls by their classes - the project's, and those named here - through a header:
  /// `header_path` (empty: none), each class in a header of its own beside it, its glue in a source beside `glue_path`.
  std::string header_path, glue_path;
  std::vector<std::string> named_too;
  /// The project as a program built with these classes carries it (each of its Blueprints as its class_shell with the
  /// key of its class), and with `cook` its Blueprints cooked (kern/game/project.h cook_blueprints).
  bool shell = false, cook = false;
  /// The classes go into a module of classes loaded into a running program (KernModule.loadClasses: the editor's example
  /// projects, tools/blueprint_module.sh, and what the editor compiles itself): every member function of a class kept,
  /// out of line - the module exports all it has (wasm-ld --export-all), and one compiled after it calls it (`declared`).
  bool loadable = false;
  /// Is a class of this key in the program already (logic::native_blueprint_registered; null: none is)? A Blueprint that
  /// has one is written declared, not defined (logic::to_cpp_declared), and without glue but how its structs are held:
  /// those that use it call it where it is. What the editor compiles are the classes it has not - a changed Blueprint
  /// and those that use it -, not those it has.
  std::function<bool(u64 key)> declared;
};

/// What it wrote.
struct BlueprintClasses {
  std::string error;   // not empty: nothing was written - why
  std::string text;    // the classes and their glue (<out.cpp>)
  std::string header;  // with a header: <out.h>
  std::vector<std::pair<std::string, std::string>> pieces;   // with a header: (path, text) of each class's header and glue
  std::string pieces_dir, glue_stem;                         // where those stand (a run of the build removes old ones)
  std::string shell, cooked;   // with `shell` / `cook`
  std::string shell_note;      // why the project stays whole (a Blueprint runs in the interpreter), or nothing
  int classes = 0;             // Blueprints written as classes (`declared` ones too)
  int declared = 0;            // of them, declared only (BlueprintClassesOf::declared)
  std::size_t blueprints = 0;  // Blueprints the documents have
  std::size_t called = 0;      // classes the program calls through the header
};

BlueprintClasses blueprint_classes(const BlueprintClassesOf& of);

}  // namespace kern::game
