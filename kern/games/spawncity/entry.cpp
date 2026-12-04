// The entry of SpawnCity (kern/docs/project.md 4.): the embedded project (kern/tools/embed_project.py) - its settings,
// its level and its program. The App is the program Blueprint SpawnCity of level/spawncity.kproject: the converter
// writes it and every other Blueprint of the program from the sources in src/ (tools/cpp_to_blueprint.py; the workflow
// SpawnCity-Konvertierung), and the game builds them as their C++ classes (build.sh: --project --classes) - the sources
// themselves are not in the game. What the page calls (sc_hud, sc_command, the tiles ...) are exports of that Blueprint.
#include "kern/app/run.h"
#include "kern/game/embedded.h"
#include "kern/game/program.h"

int kern_main() {
  return kern::run(kern::game::embedded_project());
}
