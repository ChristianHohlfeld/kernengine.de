// The project as the tests start it when the SOURCE is the program.
//
// Licensed under the Apache License 2.0 (see LICENSE in the repository root).
#pragma once

#include "kern/game/embedded.h"
#include "kern/game/project.h"

#include <vector>

namespace sc::test {

/// The game's project without the Blueprint that is its App: the test hands the engine an App of C++ (sc::game(),
/// or the test's own beside the level), and the project's App Blueprint is that same App in the other notation - a
/// program has one App (kern/games/murmel/tests/run.sh does the like for Murmel: "die App ist die Quelle"). The
/// program's libraries stay: the tests bind and call them as their classes. The comparison tests take the whole
/// project (embedded_project()): they run each Blueprint beside its source, function by function.
inline kern::game::Project source_project() {
  kern::game::Project p = kern::game::embedded_project();
  std::erase_if(p.blueprints, [](const kern::game::ProgramBlueprint& b) { return !b.logic.library && b.logic.implements == "App"; });
  return p;
}

}  // namespace sc::test
