// Host tool: the Blueprints of a Kern level as C++ classes a game links.
//
//   tools/blueprint_cpp.sh [--loadable] [--project <name.kproject>] [--jobs] <level.klevel> <out.cpp> [<out.h> [<name> ...]]
//                                                        (builds this file once, then runs it; with --project the
//                                                        project's Blueprints - the program's - too, a folder of theirs
//                                                        as an actor's; --jobs: the project is the program - the
//                                                        jobs of its Blueprints (KERN_JOB_AS) are registered;
//                                                        --loadable: for a module of classes loaded into a running
//                                                        program - BlueprintClassesOf::loadable)
//   tools/blueprint_cpp.sh --apply <level.klevel | name.kproject> [--with <name.kproject>] [--folder <name>] [--level-graph <text.cpp>] [<name> <text.cpp> ...]
//                                                        (the other way: Blueprints from their C++ texts, into a level -
//                                                        its libraries found there, then in the project --with names -
//                                                        or into a project; a level refuses an export)
//   tools/blueprint_cpp.sh --node-names                  (the names the nodes have in a Blueprint's C++)
//   tools/blueprint_cpp.sh --classes <level.klevel> <out.h> <actor> [<actor> ...]
//                                                        (only the classes of these actors' Blueprints and of the
//                                                        libraries they use, without glue (only how their structs are
//                                                        held as values), named in the namespace
//                                                        `blueprints`: what a program that calls them directly, or a
//                                                        measurement of them (tools/blueprint_bench.sh), compiles)
//   tools/blueprint_cpp.sh --formula "tan(0.5)"          (what a formula without inputs gives, with every bit)
//   tools/blueprint_cpp.sh --shell <out.kproject> --project <name.kproject> ...
//                                                        (and the project as a program built with these classes carries
//                                                        it - kern/tools/project_sources.sh: each of its Blueprints as its
//                                                        class_shell with the key of its class, ProgramBlueprint::key;
//                                                        where a Blueprint of the level or the project gets no class,
//                                                        the project as it is, and why)
//   tools/blueprint_cpp.sh --shell <out.kproject> --cook <out.cooked> --project <name.kproject> ...
//                                                        (and the Blueprints of that project as the program carries
//                                                        them cooked - kern/game/project.h cook_blueprints: read as
//                                                        the program reads the project, then cooked; the tool reads
//                                                        them back and stops when they are not what it cooked)
//
// For every Blueprint of the level - the level's own and each actor's - that a C++ compiler can
// run as it stands (logic::native_ready), <out.cpp> gets its C++ text, exactly as logic::to_cpp
// writes it (kern/docs/blueprint_cpp.md), and the glue that makes the class reachable by name and
// registers it under the graph's hash (logic::native_glue). A game that links <out.cpp> runs
// these Blueprints as compiled code: logic::Runtime finds the class by the hash of the graph it
// is given.
//
// The level stays the one source. The class only ever runs the very graph it was written from: a
// Blueprint that was changed since has another hash and runs in the interpreter until the build
// writes this file again. Blueprints that are not ready yet are named in a comment, with what is
// missing; they run in the interpreter (or the JIT).
//
// A library - a Blueprint that keeps nothing - is written before the Blueprints that use it; in
// their namespace the library's class has the name they use it by. A Blueprint that uses
// libraries is registered under the hash of the one graph it is with them (logic::link): when a
// library changes, the Blueprints that use it change with it.
//
// With <out.h>: the project's Blueprints - the program's (kern/docs/project.md 1.) - are those the program's
// own C++ calls directly, as their classes (kern/logic/blueprint_class.h). Their classes - and those
// of the libraries they use - are reached through <out.h> instead (not written into <out.cpp>),
// each once, and named there by their class names in the namespace `blueprints`
// (blueprints::qr_code_cpp), with blueprints::bind(Runtime&): it binds each of them to the object the
// runtime runs it as. Each of these classes stands in a header of its own (<out.h without .h>/<namespace>.h, with how
// its structs are held as values), its glue in a source of its own (<out.cpp without .cpp>_<namespace>.cpp): every
// file compiles by itself, with what its class needs. The program calls their functions on that object, typed and directly, with
// the types they declare - no value is packed, nothing is looked up by name. Blueprints named after
// <out.h> are called as their classes too, wherever they stand (a program's tests call Blueprints of a
// world the same way: what they prove binds those Blueprints, before the program does). Which Blueprints the
// program calls follows from where they stand - the project is the program's -, never from a folder's name.
//
// <out.cpp> and <out.h> are only rewritten when they change, so nothing recompiles for an unchanged level.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "kern/core/json.h"
#include "kern/game/blueprint_classes.h"
#include "kern/game/logic_nodes.h"
#include "kern/game/project.h"  // (game::world_export: what a level may not hold)
#include "kern/logic/engine_libraries.h"
#include "kern/logic/logic.h"

using namespace kern;

namespace {

bool read_file(const char* path, std::string& out) {
  FILE* f = std::fopen(path, "rb");
  if (!f) return false;
  char b[65536];
  std::size_t n;
  while ((n = std::fread(b, 1, sizeof b, f)) > 0) out.append(b, n);
  std::fclose(f);
  return true;
}

/// Whether a document is a project (kern/game/project.h: "format": "kern-project") - else it is a level.
bool is_project(const json::Value& doc) { return doc["format"].as_string() == "kern-project"; }

/// The Blueprint called `name` in a document: an actor's in a level, one of "blueprints" in a project (null: none).
const json::Value* graph_in(const json::Value& doc, std::string_view name) {
  for (const json::Value& a : doc[is_project(doc) ? "blueprints" : "actors"].items()) {
    if (a["name"].as_string() != name) continue;
    const json::Value* logic = is_project(doc) ? a.find("logic") : a["components"].find("logic");
    return logic && logic->is_object() ? logic : nullptr;
  }
  return nullptr;
}

/// In the level or project `doc`, the Blueprint called <name> becomes what the C++
/// text says - the text is the Blueprint's other notation (kern/docs/blueprint_cpp.md), read as the editor's C++ view
/// reads it (Apply); `level_graph`: the level's own graph instead. A Blueprint of that name that is not there yet is
/// made - an actor of a level, a Blueprint of a project -, in `folder` (null: none). The libraries the text names are the document's other Blueprints - for a
/// level, then those of `with` (its project: kern/docs/project.md 5.). 0: it is there; else the text is no Blueprint
/// that compiles, or one a level may not hold (an export: game::world_export), and what is wrong is said.
int apply_one(json::Value& doc, const char* path, const std::string& actor, const char* text_path, const json::Value* with, const char* folder,
              bool level_graph) {
  std::string text, why;
  if (!read_file(text_path, text)) {
    std::fprintf(stderr, "%s: cannot read it\n", text_path);
    return 1;
  }
  const bool project = is_project(doc);
  // (where the document holds that Blueprint: made empty where there is none yet)
  auto member = [](json::Value& of, const char* key, json::Value fresh) -> json::Value* {
    if (!of.find(key) || (fresh.is_object() && !of.find(key)->is_object()) || (fresh.is_array() && !of.find(key)->is_array())) of.set(key, std::move(fresh));
    return of.find(key);
  };
  json::Value* held = nullptr;
  if (level_graph) {
    held = member(doc, "logic", json::Value::object());
  } else {
    json::Value* entries = member(doc, project ? "blueprints" : "actors", json::Value::array());
    auto named = [&]() -> json::Value* {
      for (json::Value& a : entries->items())
        if (a["name"].as_string() == actor) return &a;
      return nullptr;
    };
    if (!named() && project) {
      json::Value b = json::Value::object();
      b.set("name", actor);
      if (folder) b.set("folder", folder);
      entries->push(std::move(b));
    } else if (!named()) {
      const f64 id = doc["nextId"].as_number(1);
      json::Value a = json::Value::object(), transform = json::Value::object();
      auto triple = [](f64 v) {
        json::Value t = json::Value::array();
        for (int k = 0; k < 3; ++k) t.push(v);
        return t;
      };
      a.set("id", id);
      a.set("name", actor);
      if (folder) a.set("folder", folder);
      transform.set("position", triple(0));
      transform.set("rotation", triple(0));
      transform.set("scale", triple(1));
      a.set("transform", std::move(transform));
      entries->push(std::move(a));
      doc.set("nextId", id + 1);
    }
    held = project ? member(*named(), "logic", json::Value::object()) : member(*member(*named(), "components", json::Value::object()), "logic", json::Value::object());
  }
  logic::Graph before, g;
  std::string error;
  if (held->is_object() && held->find("nodes")) logic::graph_from_level_json(*held, before, &error);
  // (the libraries the text names: the document's other Blueprints by their names - a level's, then its project's)
  std::map<std::string, std::unique_ptr<logic::Graph>> others;
  const logic::Blueprints all = [&](std::string_view name) -> const logic::Graph* {
    auto known = others.find(std::string(name));
    if (known != others.end()) return known->second.get();
    std::unique_ptr<logic::Graph> found;
    const json::Value* logic = level_graph || name != actor ? graph_in(doc, name) : nullptr;
    if (!logic && with) logic = graph_in(*with, name);
    if (logic) {
      found = std::make_unique<logic::Graph>();
      if (!logic::graph_from_level_json(*logic, *found)) found.reset();
    }
    return (others[std::string(name)] = std::move(found)).get();
  };
  if (!(before.empty() ? logic::from_cpp(text, g, nullptr, &error, logic::library(), all) : logic::apply_cpp(text, before, g, &error, logic::library(), all))) {
    std::fprintf(stderr, "%s: %s\n", text_path, error.c_str());
    return 1;
  }
  if (!project)  // (exports belong to the program: a level holds none - as the engine reads a level)
    if (const std::string e = game::world_export(g); !e.empty()) {
      std::fprintf(stderr, "%s: the Blueprint of %s: %s\n", path, actor.c_str(), e.c_str());
      return 1;
    }
  int errors = 0;
  // (with its libraries it is one graph: the rules that follow calls judge that one)
  logic::Graph whole;
  if (!logic::link(g, all, whole, &error)) {
    std::fprintf(stderr, "%s: %s\n", text_path, error.c_str());
    return 1;
  }
  for (const logic::Issue& i : logic::check(whole)) {
    std::fprintf(stderr, "%s: %s%s%s\n", text_path, i.error ? "error: " : "warning: ", i.text.c_str(), i.node ? (" (node " + std::to_string(i.node) + ")").c_str() : "");
    errors += i.error ? 1 : 0;
  }
  if (errors) return 1;
  *held = logic::graph_to_level_json(g);
  std::printf("%s: the Blueprint of %s is %s (%zu nodes, %zu functions)\n", path, actor.c_str(), text_path, g.nodes.size(), g.functions.size());
  return 0;
}

bool read_doc(const char* path, std::string& text, json::Value& doc) {
  std::string why;
  if (read_file(path, text) && json::parse(text, doc, &why)) return true;
  std::fprintf(stderr, "%s: %s\n", path, why.empty() ? "cannot read it" : why.c_str());
  return false;
}

/// --apply <level.klevel | name.kproject> [--with <name.kproject>] [--folder <name>] [--level-graph <text.cpp>]
/// [<name> <text.cpp> ...]: several Blueprints in the order given - a library before the Blueprints that use it; the
/// level's own graph (--level-graph) after them. The file is written when all of them were read: all of them, or
/// nothing. A level's Blueprints find libraries in the level, then in the project `--with` names; a project's only in
/// the project (kern/docs/project.md 5.). A Blueprint that is made stands in `--folder` (none: in no folder).
int apply(int argc, char** argv) {
  const char* path = argv[2];
  const char *with_path = nullptr, *folder = nullptr, *graph_text = nullptr;
  std::vector<std::pair<std::string, const char*>> pairs;
  for (int k = 3; k < argc; ++k) {
    const std::string a = argv[k];
    if ((a == "--with" || a == "--folder" || a == "--level-graph") && k + 1 < argc) {
      (a == "--with" ? with_path : a == "--folder" ? folder : graph_text) = argv[++k];
    } else if (a.starts_with("--") || k + 1 >= argc) {
      std::fprintf(stderr, "--apply: %s: give <name> <text.cpp> pairs, --with <name.kproject>, --folder <name> or --level-graph <text.cpp>\n", a.c_str());
      return 2;
    } else {
      pairs.push_back({a, argv[++k]});
    }
  }
  std::string text, with_text;
  json::Value doc, with;
  if (!read_doc(path, text, doc) || (with_path && !read_doc(with_path, with_text, with))) return 1;
  if (with_path && is_project(doc)) {
    std::fprintf(stderr, "%s: --with %s: a Blueprint of the program finds its libraries only in the project (kern/docs/project.md 5.)\n", path, with_path);
    return 2;
  }
  if (graph_text && is_project(doc)) {
    std::fprintf(stderr, "%s: --level-graph: a project has no level graph (a level has one)\n", path);
    return 2;
  }
  if (with_path && !is_project(with)) {
    std::fprintf(stderr, "--with %s: not a Kern project (format must be \"kern-project\")\n", with_path);
    return 2;
  }
  for (const auto& [name, file] : pairs)
    if (apply_one(doc, path, name, file, with_path ? &with : nullptr, folder, false) != 0) return 1;
  if (graph_text && apply_one(doc, path, "the level's graph", graph_text, with_path ? &with : nullptr, folder, true) != 0) return 1;
  const std::string out = json::stringify(doc, is_project(doc) ? 2 : 1) + "\n";
  if (out != text) {
    FILE* f = std::fopen(path, "wb");
    if (!f || std::fwrite(out.data(), 1, out.size(), f) != out.size() || std::fclose(f) != 0) {
      std::fprintf(stderr, "cannot write %s\n", path);
      return 1;
    }
  }
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  (void)game::logic_node_shapes_registered();  // the gameplay nodes, as the library knows them
  // (the run that writes the engine's libraries: its level holds the new ones - kern/logic/engine_libraries.h)
  if (const char* off = std::getenv("KERN_ENGINE_LIBRARIES"); off && std::string(off) == "off") logic::engine_libraries_off();
  if (argc >= 3 && std::string(argv[1]) == "--apply") return apply(argc, argv);
  if (argc == 2 && std::string(argv[1]) == "--node-names") {
    // (the names the nodes have in a Blueprint's C++ - math_add, list_get ...: nothing else of a Blueprint is called so)
    for (const auto& d : logic::library().all()) {
      std::string name = d->type;
      for (char& ch : name) if (ch == '.') ch = '_';
      std::printf("%s\n", name.c_str());
    }
    return 0;
  }
  if (argc == 3 && std::string(argv[1]) == "--formula") {
    // (what a formula without inputs gives: the number as the language computes it - its own sin, cos, tan ... -,
    // said with every bit: C's hexadecimal notation of a double)
    const logic::Formula f = logic::Formula::constant(argv[2]);
    if (!f.ok()) {
      std::fprintf(stderr, "%s: %s\n", argv[2], f.error().c_str());
      return 1;
    }
    // (its type, then its value with every bit: C's hexadecimal notation of a floating number, a whole one in decimal)
    const logic::Value v = logic::Value::of_bits(logic::pin_type_of(f.result()), f.evaluate(nullptr, 0));
    if (f.result() == logic::num::Kind::f64) std::printf("f64 %a\n", v.as<f64>());
    else if (f.result() == logic::num::Kind::f32) std::printf("f32 %a\n", static_cast<f64>(v.as<f32>()));
    else std::printf("%s %s\n", std::string(logic::num::kind_name(f.result())).c_str(), logic::number_as_text(v).c_str());
    return 0;
  }
  // --loadable: the classes go into a module of classes (kern/game/blueprint_classes.h BlueprintClassesOf::loadable)
  bool loadable = false;
  if (argc >= 4 && std::string(argv[1]) == "--loadable") loadable = true, argv += 1, argc -= 1;
  // --shell <out.kproject>: the project as the program carries it (see the head of this file)
  const char* shell_path = nullptr;
  if (argc >= 4 && std::string(argv[1]) == "--shell") shell_path = argv[2], argv += 2, argc -= 2;
  // --cook <out.cooked>: its Blueprints cooked as well (see the head of this file)
  const char* cook_path = nullptr;
  if (shell_path && argc >= 4 && std::string(argv[1]) == "--cook") cook_path = argv[2], argv += 2, argc -= 2;
  // --project <name.kproject>: the project's Blueprints too (the program's - kern/docs/project.md), beside the level's
  const char* project_path = nullptr;
  if (argc >= 4 && std::string(argv[1]) == "--project") project_path = argv[2], argv += 2, argc -= 2;
  // --jobs: the project is the program (kern/tools/project_sources.sh): the jobs of its Blueprints (Function::job,
  // KERN_JOB_AS) are registered with the engine - where a C++ program is, it registers its own (KERN_JOB)
  bool jobs = false;
  if (argc >= 3 && std::string(argv[1]) == "--jobs") jobs = true, argv += 1, argc -= 1;
  // --classes: only these actors' Blueprints and the libraries they use, as classes without glue
  std::set<std::string> only;
  const bool classes_only = argc >= 5 && std::string(argv[1]) == "--classes";
  if (classes_only) {
    for (int k = 4; k < argc; ++k) only.insert(argv[k]);
    argv += 1, argc -= 1;
  }
  if (argc < 3 || std::string(argv[1]) == "--apply") {
    std::fprintf(stderr, "usage: blueprint_cpp [--project <name.kproject>] <level.klevel> <out.cpp> [<out.h> [<name> ...]]\n       blueprint_cpp [--project <name.kproject>] --classes <level.klevel> <out.h> <name> [<name> ...]\n       blueprint_cpp --apply <level.klevel | name.kproject> [--with <name.kproject>] [--folder <name>] [--level-graph <text.cpp>] [<name> <text.cpp> ...]\n       blueprint_cpp --node-names\n       blueprint_cpp --formula <formula without inputs>\n");
    return 2;
  }
  // (the header of the Blueprints the program calls by their classes: the project's, and those named after it)
  const char* header_path = !classes_only && argc >= 4 ? argv[3] : nullptr;
  std::string text, why;
  json::Value doc;
  if (!read_file(argv[1], text) || !json::parse(text, doc, &why)) {
    std::fprintf(stderr, "%s: %s\n", argv[1], why.empty() ? "cannot read it" : why.c_str());
    return 1;
  }
  std::string project_text;
  json::Value project_doc;
  if (project_path) {
    if (!read_doc(project_path, project_text, project_doc)) return 1;
    if (!is_project(project_doc)) {
      std::fprintf(stderr, "--project %s: not a Kern project (format must be \"kern-project\")\n", project_path);
      return 1;
    }
  }
  // (the classes, as Kern Studio writes them too - kern/game/blueprint_classes.h)
  game::BlueprintClassesOf of;
  of.level = &doc;
  of.level_path = argv[1];
  of.project = project_path ? &project_doc : nullptr;
  of.jobs = jobs;
  of.classes_only = classes_only;
  of.only = only;
  of.loadable = loadable;
  if (header_path) {
    of.header_path = header_path;
    of.glue_path = argv[2];
    for (int k = 4; k < argc; ++k) of.named_too.push_back(argv[k]);
  }
  of.shell = shell_path != nullptr;
  of.cook = cook_path != nullptr;
  game::BlueprintClasses made = game::blueprint_classes(of);
  if (!made.error.empty()) {
    std::fprintf(stderr, "%s\n", made.error.c_str());
    return 1;
  }
  auto write = [](const char* path, const std::string& text) {
    std::string before;
    if (read_file(path, before) && before == text) return true;
    FILE* f = std::fopen(path, "wb");
    if (!f || std::fwrite(text.data(), 1, text.size(), f) != text.size() || std::fclose(f) != 0) {
      std::fprintf(stderr, "cannot write %s\n", path);
      return false;
    }
    return true;
  };
  if (header_path) {
    // (the headers and sources of the classes; those of classes the level has no more go)
    std::error_code ec;
    std::filesystem::create_directories(made.pieces_dir, ec);
    std::set<std::string> now;
    for (const auto& [path, piece] : made.pieces) {
      if (!write(path.c_str(), piece)) return 1;
      now.insert(std::filesystem::path(path).lexically_normal().string());
    }
    const std::string& glue_stem = made.glue_stem;
    const std::filesystem::path glue_dir = std::filesystem::path(glue_stem).parent_path().empty() ? std::filesystem::path(".") : std::filesystem::path(glue_stem).parent_path();
    const std::string glue_prefix = std::filesystem::path(glue_stem).filename().string() + "_kern_blueprint_";
    for (const std::filesystem::path dir : {std::filesystem::path(made.pieces_dir), glue_dir})
      for (const auto& e : std::filesystem::directory_iterator(dir, ec)) {
        const std::string file = e.path().filename().string();
        const bool ours = dir == glue_dir ? file.starts_with(glue_prefix) && file.ends_with(".cpp") : file.starts_with("kern_blueprint_") && file.ends_with(".h");
        if (!ours) continue;
        const std::string kept = (dir == glue_dir ? (glue_dir / file) : (std::filesystem::path(made.pieces_dir) / file)).lexically_normal().string();
        if (!now.count(kept)) std::filesystem::remove(e.path(), ec);
      }
    if (!write(header_path, made.header)) return 1;
  }
  if (!write(argv[2], made.text)) return 1;
  if (shell_path) {
    if (!made.shell_note.empty()) std::printf("%s: %s\n", shell_path, made.shell_note.c_str());
    if (!write(shell_path, made.shell)) return 1;
    if (cook_path && !write(cook_path, made.cooked)) return 1;
  }
  std::printf("%s: %d of %zu Blueprint(s) as C++ classes", argv[2], made.classes, made.blueprints);
  if (header_path) std::printf(" - %zu of them in %s, which the program calls (the project's) and the libraries they use", made.called, header_path);
  std::printf("\n");
  return 0;
}
