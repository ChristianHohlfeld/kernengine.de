// The editor's built-in levels (File > New, kern/game/demos.h level_templates) that have Blueprints, written as a
// project of their own: each level as <id>.klevel and templates.kproject naming them. tools/build_studio.sh compiles
// the Blueprints of that project to their C++ classes (tools/blueprint_module.sh: generated/templates.classes.wasm),
// and the editor loads them when it starts - a template then plays at once, as a level without Blueprints does,
// instead of waiting for the page to compile its Blueprints first.
//
//   template_levels <out-dir>      prints the levels it wrote, one a line
//
// Built by kern/tools/build_native.sh (the engine without the editor).
#include "kern/core/json.h"
#include "kern/game/demos.h"

#include <cstdio>
#include <string>

using namespace kern;

namespace {

bool write(const std::string& path, const std::string& text) {
  std::FILE* f = std::fopen(path.c_str(), "wb");
  if (!f) return false;
  const bool ok = std::fwrite(text.data(), 1, text.size(), f) == text.size();
  return std::fclose(f) == 0 && ok;
}

bool has_blueprints(const game::Level& l) {
  if (!l.logic.empty()) return true;
  for (const game::Actor& a : l.actors)
    if (a.logic && !a.logic->empty()) return true;
  return false;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    std::fprintf(stderr, "usage: template_levels <out-dir>\n");
    return 2;
  }
  const std::string dir = argv[1];
  json::Value levels = json::Value::array();
  for (const game::LevelTemplate& t : game::level_templates()) {
    const game::Level l = t.make();
    if (!has_blueprints(l)) continue;
    const std::string name = std::string(t.id) + ".klevel";
    if (!write(dir + "/" + name, game::to_text(l))) {
      std::fprintf(stderr, "template_levels: cannot write %s/%s\n", dir.c_str(), name.c_str());
      return 1;
    }
    levels.push(name);
    std::printf("%s\n", name.c_str());
  }
  json::Value project = json::Value::object();
  project.set("format", "kern-project");
  project.set("version", 1);
  project.set("name", "Templates");
  project.set("levels", std::move(levels));
  if (!write(dir + "/templates.kproject", json::stringify(project, 2))) {
    std::fprintf(stderr, "template_levels: cannot write %s/templates.kproject\n", dir.c_str());
    return 1;
  }
  return 0;
}
