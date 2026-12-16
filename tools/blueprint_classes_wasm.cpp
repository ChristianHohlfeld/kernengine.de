// Kern Studio's writer of its project's Blueprint classes, as WebAssembly in the compiler's worker
// (kern/web/studio/compile_worker.mjs): game::blueprint_classes - what tools/blueprint_cpp and the editor write -, off
// the editor's thread. The editor hands over its documents as they are and the keys it has classes of
// (projectClassesInput); this writes the text the worker compiles. Built by tools/build_compiler.sh from the sources of
// tools/blueprint_cpp, with this file for its main: the same keys, the same text.
//
//   kern_classes_alloc(n) -> p       memory for the input
//   kern_classes_write(p, n) -> r     input: {"level": text, "project": text | null, "levelPath": text, "declared": [hex keys]}
//                                     r: "O" + the classes' text, or "E" + why not; kern_classes_size() its bytes
#include <cstdlib>
#include <set>
#include <string>

#include "kern/core/json.h"
#include "kern/game/blueprint_classes.h"
#include "kern/game/logic_nodes.h"

namespace {
std::string result;
}  // namespace

extern "C" {
__attribute__((export_name("kern_classes_alloc"))) void* kern_classes_alloc(unsigned long n) { return std::malloc(n); }
__attribute__((export_name("kern_classes_free"))) void kern_classes_free(void* p) { std::free(p); }
__attribute__((export_name("kern_classes_size"))) unsigned long kern_classes_size() { return result.size(); }
__attribute__((export_name("kern_classes_write"))) const char* kern_classes_write(const char* in, unsigned long n) {
  using namespace kern;
  (void)game::logic_node_shapes_registered();  // (the gameplay nodes, as the library knows them - as tools/blueprint_cpp)
  json::Value input, level, project;
  std::string why;
  const auto fail = [&](const std::string& text) { result = "E" + text; return result.c_str(); };
  if (!json::parse(std::string_view(in, n), input, &why)) return fail("the input: " + why);
  if (!json::parse(input["level"].as_string(), level, &why)) return fail("the level: " + why);
  const bool has_project = input["project"].is_string();
  if (has_project && !json::parse(input["project"].as_string(), project, &why)) return fail("the project: " + why);
  std::set<u64> declared;
  for (const json::Value& k : input["declared"].items()) declared.insert(std::strtoull(k.as_string().c_str(), nullptr, 16));
  game::BlueprintClassesOf of;
  of.level = &level;
  of.level_path = input["levelPath"].as_string();
  of.project = has_project ? &project : nullptr;
  of.jobs = true;
  of.loadable = true;
  of.declared = [&](u64 key) { return declared.count(key) != 0; };
  game::BlueprintClasses made = game::blueprint_classes(of);
  if (!made.error.empty()) return fail(made.error);
  result = "O" + made.text;
  return result.c_str();
}
}
