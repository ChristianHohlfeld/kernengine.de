// The project as the tests start it when the SOURCE is the program.
//
// Licensed under the Apache License 2.0 (see LICENSE in the repository root).
#pragma once

#include "kern/game/embedded.h"
#include "kern/game/project.h"

namespace sc::test {

/// The game's project without its program Blueprints: sc::game() is the App the test hands to the engine, and those
/// Blueprints are the same program in the other notation - a program has one App (kern/games/murmel/tests/run.sh does
/// the same for Murmel: "die App ist die Quelle"). The comparison tests keep the whole project (embedded_project()):
/// they run each Blueprint beside its source, function by function.
inline kern::game::Project source_project() {
  kern::game::Project p = kern::game::embedded_project();
  p.blueprints.clear();
  return p;
}

}  // namespace sc::test
