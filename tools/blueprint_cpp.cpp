// Host tool: the Blueprints of a Kern level as C++ classes a game links.
//
//   tools/blueprint_cpp.sh [--project <name.kproject>] [--jobs] <level.klevel> <out.cpp> [<out.h> [<name> ...]]
//                                                        (builds this file once, then runs it; with --project the
//                                                        project's Blueprints - the program's - too, a folder of theirs
//                                                        as an actor's; --jobs: the project is the program - the
//                                                        jobs of its Blueprints (KERN_JOB_AS) are registered)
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
  // (owner as the file says it, the name the others use it by, the graph)
  struct Found {
    std::string owner, name;
    const json::Value* graph;
  };
  std::vector<Found> found;
  std::set<std::string> called;  // (the Blueprints whose classes the program calls: the project's)
  std::set<std::string> named_too;  // (and those named after the header, wherever they stand)
  if (header_path)
    for (int k = 4; k < argc; ++k) named_too.insert(argv[k]), called.insert(argv[k]);
  if (const json::Value* g = doc.find("logic"); g && g->is_object()) found.push_back({"the level", "Level", g});
  std::map<std::string, std::string> where;  // (a name: where it stands - a name stands once, in the level or in the project)
  auto take = [&](const json::Value& a, const json::Value* g, const std::string& owner, bool program) {
    const std::string n = a["name"].as_string();
    if (!g || !g->is_object()) return true;
    if (where.count(n)) {
      std::fprintf(stderr, "%s: the Blueprint %s stands as %s and as %s - rename one (kern/docs/project.md 5.)\n", argv[1], n.c_str(), where[n].c_str(), owner.c_str());
      return false;
    }
    where[n] = owner;
    found.push_back({owner, n, g});
    if (header_path && program) called.insert(n);
    named_too.erase(n);
    return true;
  };
  for (const json::Value& a : doc["actors"].items())
    if (!take(a, a["components"].find("logic"), "actor \"" + a["name"].as_string() + "\"", false)) return 1;
  if (project_path)
    for (const json::Value& b : project_doc["blueprints"].items())
      if (!take(b, b.find("logic"), "the project's Blueprint \"" + b["name"].as_string() + "\"", true)) return 1;
  if (header_path && called.empty()) {
    std::fprintf(stderr, "%s: no Blueprint the program calls as its class - its classes are the project's Blueprints (--project <name.kproject>), and those named after %s\n", argv[1], header_path);
    return 1;
  }

  std::string name = argv[1];
  if (const std::size_t slash = name.find_last_of("/\\"); slash != std::string::npos) name.erase(0, slash + 1);
  std::string out = "// Generated from " + name + " by tools/blueprint_cpp - do not edit: these are the level's Blueprints\n"
                    "// as C++ classes (kern/docs/blueprint_cpp.md). Change the Blueprint in the level; the build writes\n"
                    "// this file again.\n"
                    "#include \"kern/logic/blueprint.h\"\n"
                    "#include \"kern/logic/blueprint_class.h\"  // (the exports of Blueprints: KERN_EXPORT_AS)\n";
  std::string header;  // (with <out.h>: the classes the program calls, and the libraries they use)
  // With a header, each class of it is written into a header of its own (<out.h without .h>/<namespace>.h, which
  // includes those of the libraries it uses) and its glue into a source of its own (<out.cpp without .cpp>_<namespace>.cpp):
  // every file is compiled by itself and needs only what its class needs. <out.h> includes them all.
  std::string pieces_dir, pieces_include, glue_stem;
  std::vector<std::pair<std::string, std::string>> pieces;  // (path, text) of the headers and sources of the classes
  std::map<std::string, std::string> piece_of;              // a class of the header (by its Blueprint's name): its header, as included
  if (header_path) {
    std::string included = header_path;
    if (const std::size_t slash = included.find_last_of("/\\"); slash != std::string::npos) included.erase(0, slash + 1);
    pieces_include = included.substr(0, included.size() > 2 && included.ends_with(".h") ? included.size() - 2 : included.size());
    pieces_dir = std::string(header_path).substr(0, std::string(header_path).size() - included.size()) + pieces_include;
    glue_stem = argv[2];
    if (glue_stem.ends_with(".cpp")) glue_stem.resize(glue_stem.size() - 4);
    header = "// Generated from " + name + " by tools/blueprint_cpp - do not edit: the program's Blueprints (the project's)\n"
             "// - those the program's own C++ calls directly, as their classes - and the libraries\n"
             "// they use (kern/logic/blueprint_class.h, kern/docs/blueprint_cpp.md). Change the Blueprint in the level;\n"
             "// the build writes this file again.\n"
             "#pragma once\n\n"
             "#include \"kern/logic/blueprint.h\"\n"
             "#include \"kern/logic/blueprint_class.h\"\n";
  }
  bool every_class = true;   // (each Blueprint of the level and the project gets its class: --shell may leave out their bodies)
  // Every Blueprint of the level, by the name the others use it by (an actor's name).
  struct Held {
    std::string owner, name;
    logic::Graph g;
    bool done = false;
  };
  std::vector<Held> held;
  for (const auto& [owner, found_name, json] : found) {
    Held h;
    h.owner = owner;
    h.name = found_name;
    std::string error;
    if (!logic::graph_from_level_json(*json, h.g, &error)) {
      std::fprintf(stderr, "%s: the Blueprint of %s: %s\n", argv[1], owner.c_str(), error.c_str());
      return 1;
    }
    if (h.g.empty()) continue;
    logic::cpp_names(h.g);  // (as the level loader does for levels from before names had to be C++ names)
    held.push_back(std::move(h));
  }
  // The engine's libraries are the engine's (kern/logic/engine_libraries.h): no Blueprint of a level or a project is
  // one, a library of the engine a Blueprint uses is there without one (its class written from the engine's graph: the
  // fields bind as the engine's header declares them), and each Blueprint is given what it uses of them - as the level
  // loader does.
  {
    for (const Held& h : held)
      if (h.owner != "the level" && logic::is_engine_library(h.name)) {
        std::fprintf(stderr, "%s: the Blueprint of %s is called like the engine's library %s - the engine's libraries are the engine's, a level does not hold them\n",
                     argv[1], h.owner.c_str(), h.name.c_str());
        return 1;
      }
    for (std::size_t k = 0; k < held.size(); ++k) {
      const std::vector<std::string> uses = held[k].g.uses;
      for (const std::string& used : uses)
        if (logic::is_engine_library(used) && std::none_of(held.begin(), held.end(), [&](const Held& o) { return o.owner != "the level" && o.name == used; })) {
          Held e;
          e.owner = "the engine's library " + used;
          e.name = used;
          e.g = *logic::engine_library(used);
          held.push_back(std::move(e));
        }
    }
    const logic::Blueprints project_of = [&](std::string_view name) -> const logic::Graph* {
      for (const Held& h : held)
        if (h.owner != "the level" && h.name == name) return &h.g;
      return nullptr;
    };
    for (Held& h : held) {
      std::string why;
      if (!logic::is_engine_library(h.name) && !logic::hold_engine(h.g, project_of, &why)) {
        std::fprintf(stderr, "%s: the Blueprint of %s: %s\n", argv[1], h.owner.c_str(), why.c_str());
        return 1;
      }
    }
  }
  const logic::Blueprints all = [&](std::string_view name) -> const logic::Graph* {
    for (const Held& h : held)
      if (h.owner != "the level" && h.name == name) return &h.g;
    return nullptr;
  };
  if (classes_only) {  // (the actors asked for and, through `uses`, every library they need)
    for (std::vector<std::string> todo(only.begin(), only.end()); !todo.empty();) {
      const std::string next = todo.back();
      todo.pop_back();
      const logic::Graph* g = all(next);
      if (!g) {
        std::fprintf(stderr, "%s: no actor %s with a Blueprint\n", argv[1], next.c_str());
        return 1;
      }
      for (const std::string& used : g->uses)
        if (only.insert(used).second) todo.push_back(used);
    }
    std::erase_if(held, [&](const Held& h) { return h.owner == "the level" || !only.count(h.name); });
    out = "// Generated from " + name + " by tools/blueprint_cpp --classes - do not edit: the classes of Blueprints of the\n"
          "// level (kern/docs/blueprint_cpp.md), without glue, named in the namespace blueprints.\n"
          "#pragma once\n#include \"kern/logic/blueprint.h\"\n";
  }
  std::string aliases;  // (--classes: every class by its name)
  std::map<std::string, std::string> classes_of;  // a library that is written: its class, with its namespace
  std::set<u64> written;
  int classes = 0;
  // What goes into the header: the Blueprints of the folder and, before them, the libraries they use - and
  // those the libraries use (by their names, as `uses` says them).
  std::set<std::string> in_header;
  for (std::vector<std::string> todo(called.begin(), called.end()); !todo.empty();) {
    const std::string next = todo.back();
    todo.pop_back();
    if (!in_header.insert(next).second) continue;
    if (const logic::Graph* g = all(next)) todo.insert(todo.end(), g->uses.begin(), g->uses.end());
  }
  std::vector<std::pair<std::string, std::string>> named;  // (in the header: a class's name, and the class with its namespace)
  std::vector<std::string> binds;                          // (the namespaces of the classes of the header, each once)
  std::set<std::string> out_includes;                      // (the headers of classes of the header that Blueprints of <out.cpp> use)
  const std::string header_path_name = header_path ? std::string(header_path).substr(std::string(header_path).find_last_of("/\\") + 1) : "";
  // A library before the Blueprints that use it: what is written next is one whose libraries
  // are all written (or one that waits for nothing).
  for (std::size_t left = held.size(); left > 0;) {
    Held* next = nullptr;
    for (Held& h : held) {
      if (h.done) continue;
      bool ready = true;
      for (const std::string& used : h.g.uses) ready = ready && (classes_of.count(used) || !all(used) || std::any_of(held.begin(), held.end(), [&](const Held& o) { return o.name == used && o.done; }));
      if (ready) { next = &h; break; }
    }
    if (!next)  // (libraries that use each other: logic::link says so below)
      for (Held& h : held)
        if (!h.done) { next = &h; break; }
    Held& h = *next;
    h.done = true;
    --left;
    const logic::Graph& g = h.g;
    const std::string& owner = h.owner;
    std::string error;
    out += "\n// ---------------------------------------------------------------------------\n// The Blueprint of " + owner;
    // (with its libraries it is one graph: what runs, and what the rules that follow calls judge)
    logic::Graph whole;
    const bool to_header = h.owner != "the level" && in_header.count(h.name);
    if (!logic::native_ready(g, &why) || !logic::link(g, all, whole, &why) || !logic::native_ready(whole, &why)) {
      if (classes_only || to_header) {  // (asked for as a class, or the program calls it as its class: there must be one)
        std::fprintf(stderr, "%s: the Blueprint of %s %s: %s\n", argv[1], owner.c_str(), to_header ? "is called by the program as its class, but it has none" : "has no class", why.c_str());
        return 1;
      }
      out += ": runs in the interpreter -\n// " + why + "\n";
      every_class = false;
      continue;
    }
    // (a class is the Blueprint as the engine's rules have it: the runtime trusts the class of the same graph and does not
    // check it again when it runs it - logic::Runtime::add -, so a graph the rules refuse gets none; it is refused here)
    {
      std::string refused;
      for (const logic::Issue& i : logic::check(whole))
        if (i.error) refused += (refused.empty() ? "" : "; ") + i.text + (i.node ? " (node " + std::to_string(i.node) + ")" : "");
      if (!refused.empty()) {
        std::fprintf(stderr, "%s: the Blueprint of %s breaks the rules of the language, it gets no class: %s\n", argv[1], owner.c_str(), refused.c_str());
        return 1;
      }
    }
    std::string uses;
    for (const std::string& used : g.uses) {
      if (!classes_of.count(used)) why = "its library " + used + " is not written as a class";
      else uses += "using " + used + " = " + classes_of[used] + ";\n";
    }
    if (std::any_of(g.uses.begin(), g.uses.end(), [&](const std::string& used) { return !classes_of.count(used); })) {
      if (to_header) {
        std::fprintf(stderr, "%s: the Blueprint of %s is called by the program as its class, but %s\n", argv[1], owner.c_str(), why.c_str());
        return 1;
      }
      out += ": runs in the interpreter -\n// " + why + "\n";
      every_class = false;
      continue;
    }
    const std::string cls = logic::cpp_class_name(h.name, g);  // (each class has a namespace of its own, below)
    // (a namespace of its own, named by the graph's hash and the class's name: the class meets no other
    // class of that name - not the game's, not another level's; two libraries whose graphs are the same
    // - both empty - are two classes, each by its own name)
    u64 key = logic::graph_hash(whole);
    for (unsigned char ch : cls) key = (key ^ ch) * 0x100000001b3ull;
    char space[48];
    std::snprintf(space, sizeof space, "kern_blueprint_%016llx", static_cast<unsigned long long>(key));
    if (g.library) classes_of[h.name] = std::string("::") + space + "::" + cls;
    if (classes_only) aliases += "using " + cls + " = ::" + space + "::" + cls + ";\n";
    if (to_header) named.push_back({cls, std::string("::") + space + "::" + cls});
    if (!written.insert(key).second) {
      out += ": the same Blueprint as one above.\n";
      continue;
    }
    std::string code, glue;
    if (!logic::to_cpp(g, cls, code, &error) || !logic::native_glue(g, cls, glue, &error, logic::library(), space, all, classes_only, jobs)) {
      std::fprintf(stderr, "%s: the Blueprint of %s: %s\n", argv[1], owner.c_str(), error.c_str());
      return 1;
    }
    if (to_header) {  // (the class in the header, its glue here)
      // How its structs are held as values (kern::logic::detail::Held) goes with the class into the header: every file of
      // the program that includes it compiles the class's functions, and those that hand a struct to a node of the engine
      // need it there. The glue here has it no more (each specialization once in the program).
      std::string held;
      if (!logic::native_glue(g, cls, held, &error, logic::library(), space, all, true)) {
        std::fprintf(stderr, "%s: the Blueprint of %s: %s\n", argv[1], owner.c_str(), error.c_str());
        return 1;
      }
      if (!held.empty()) {
        const std::size_t at = glue.find(held);
        if (at == std::string::npos) {
          std::fprintf(stderr, "%s: the Blueprint of %s: its glue does not hold how its structs are held as values\n", argv[1], owner.c_str());
          return 1;
        }
        glue.erase(at, held.size());
      }
      std::string includes;
      for (const std::string& used : g.uses)
        if (piece_of.count(used)) includes += "#include \"" + piece_of[used] + "\"\n";
      const std::string piece = pieces_include + "/" + space + ".h";
      piece_of[h.name] = piece;
      pieces.push_back({pieces_dir + "/" + space + ".h",
                        "// Generated from " + name + " by tools/blueprint_cpp - do not edit: the class of the Blueprint of " + owner +
                            " (one of\n// " + header_path_name + "; kern/docs/blueprint_cpp.md). Change the Blueprint in the level; the build writes this file again.\n"
                            "#pragma once\n\n#include \"kern/logic/blueprint.h\"\n#include \"kern/logic/blueprint_class.h\"\n" + includes +
                            "\n// ---------------------------------------------------------------------------\n// The Blueprint of " + owner + "\n" +
                            std::string("namespace ") + space + " {\n\n" + uses + (uses.empty() ? "" : "\n") + code + "\n" + held + "}  // namespace " + space + "\n"});
      header += "#include \"" + piece + "\"  // the Blueprint of " + owner + "\n";
      pieces.push_back({glue_stem + "_" + space + ".cpp",
                        "// Generated from " + name + " by tools/blueprint_cpp - do not edit: how the engine reaches the Blueprint of " + owner +
                            "\n// (its class: " + piece + "). Change the Blueprint in the level; the build writes this file again.\n"
                            "#include \"kern/logic/blueprint.h\"\n#include \"kern/logic/blueprint_class.h\"  // (the exports of Blueprints: KERN_EXPORT_AS)\n"
                            "#include \"" + piece + "\"\n\n" + std::string("namespace ") + space + " {\n\n" + glue + "\n}  // namespace " + space + "\n\n"
                            "// (how blueprints::bind binds it)\nnamespace blueprints {\nbool bind_" + space + "(kern::logic::Runtime& logic) { return kern::logic::bind_blueprint<::" + space + "::" + cls + ">(logic, \"" + cls + "\"); }\n}  // namespace blueprints\n"});
      binds.push_back(space);
      out += " (its class: " + piece + ", its glue: " + glue_stem.substr(glue_stem.find_last_of("/\\") + 1) + "_" + space + ".cpp)\n";
    } else {
      for (const std::string& used : g.uses)
        if (piece_of.count(used)) out_includes.insert(piece_of[used]);
      out += std::string("\nnamespace ") + space + " {\n\n" + uses + (uses.empty() ? "" : "\n") + code + "\n" + glue + "\n}  // namespace " + space + "\n";
    }
    ++classes;
  }
  if (classes_only) out += "\nnamespace blueprints {\n" + aliases + "}  // namespace blueprints\n";
  if (header_path) {
    for (const std::string& c : named_too) {
      std::fprintf(stderr, "%s: no Blueprint %s (an actor's%s)\n", argv[1], c.c_str(), project_path ? " or the project's" : "");
      return 1;
    }
    for (const std::string& c : called)
      if (std::none_of(held.begin(), held.end(), [&](const Held& h) { return h.owner != "the level" && h.name == c; })) {
        std::fprintf(stderr, "%s: the Blueprint %s the program calls as its class is empty\n", argv[1], c.c_str());
        return 1;
      }
    // The classes by their names, and how the program binds them (each to the object the runtime runs it as).
    header += "\n// ---------------------------------------------------------------------------\n"
              "// The classes by their names: the program's C++ calls their functions on the object blueprints::bind\n"
              "// binds (kern::logic::blueprint<blueprints::Name>()), with the types they declare.\n"
              "namespace blueprints {\n\n";
    for (const auto& [cls, full] : named) header += "using " + cls + " = " + full + ";\n";
    header += "\n/// Binds each class above to the object `logic` runs its Blueprint as (kern::logic::bind_blueprint) - once the\n"
              "/// level's logic has started. False: one of them has no Blueprint there that runs as its class.\n"
              "bool bind(kern::logic::Runtime& logic);\n\n}  // namespace blueprints\n";
    out += "\n// ---------------------------------------------------------------------------\n"
           "// How the program binds the classes of the header (blueprints::bind; each binds in the source of its glue).\n"
           "namespace blueprints {\n"
           "bool bind(kern::logic::Runtime& logic);  // (as " + header_path_name + " declares it)\n";
    for (const std::string& b : binds) out += "bool bind_" + b + "(kern::logic::Runtime& logic);\n";
    out += "}  // namespace blueprints\n"
           "bool blueprints::bind(kern::logic::Runtime& logic) {\n  (void)logic;\n  bool all = true;\n";
    for (const std::string& b : binds) out += "  all = bind_" + b + "(logic) && all;\n";
    out += "  return all;\n}\n";
    // (<out.cpp> includes the classes of the header its own Blueprints use - after its first lines)
    std::string inc;
    for (const std::string& i : out_includes) inc += "#include \"" + i + "\"\n";
    const std::size_t at = out.find("\n\n");
    out.insert(at == std::string::npos ? out.size() : at + 1, inc);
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
    std::filesystem::create_directories(pieces_dir, ec);
    std::set<std::string> now;
    for (const auto& [path, text] : pieces) {
      if (!write(path.c_str(), text)) return 1;
      now.insert(std::filesystem::path(path).lexically_normal().string());
    }
    const std::filesystem::path glue_dir = std::filesystem::path(glue_stem).parent_path().empty() ? std::filesystem::path(".") : std::filesystem::path(glue_stem).parent_path();
    const std::string glue_prefix = std::filesystem::path(glue_stem).filename().string() + "_kern_blueprint_";
    for (const std::filesystem::path dir : {std::filesystem::path(pieces_dir), glue_dir})
      for (const auto& e : std::filesystem::directory_iterator(dir, ec)) {
        const std::string file = e.path().filename().string();
        const bool ours = dir == glue_dir ? file.starts_with(glue_prefix) && file.ends_with(".cpp") : file.starts_with("kern_blueprint_") && file.ends_with(".h");
        if (!ours) continue;
        const std::string kept = (dir == glue_dir ? (glue_dir / file) : (std::filesystem::path(pieces_dir) / file)).lexically_normal().string();
        if (!now.count(kept)) std::filesystem::remove(e.path(), ec);
      }
    if (!write(header_path, header)) return 1;
  }
  if (!write(argv[2], out)) return 1;
  if (shell_path) {
    // the project as the program built with these classes carries it: each of its Blueprints as its class_shell, with the
    // key its class is registered under (the same `all` as native_glue's) - or, where a Blueprint of the level or the
    // project runs in the interpreter, as it is (that one needs the whole graphs of the libraries it uses)
    if (!project_path) {
      std::fprintf(stderr, "--shell %s: without --project there is no project to write\n", shell_path);
      return 1;
    }
    json::Value shell = project_doc;
    if (every_class) {
      logic::BlueprintKeys keys;
      if (json::Value* bps = shell.find("blueprints"); bps && bps->is_array())
        for (json::Value& b : bps->items()) {
          const std::string bname = b["name"].as_string();
          const auto h = std::find_if(held.begin(), held.end(), [&](const Held& x) { return x.owner.rfind("the project's Blueprint", 0) == 0 && x.name == bname; });
          if (h == held.end()) continue;   // (one without a graph: nothing to carry)
          const u64 key = logic::blueprint_key(h->g, all, &keys);
          if (!key) {
            std::fprintf(stderr, "--shell: the Blueprint %s: a library it uses is not there\n", bname.c_str());
            return 1;
          }
          char hex[24];
          std::snprintf(hex, sizeof hex, "%016llx", static_cast<unsigned long long>(key));
          b.set("class", hex);
          b.set("logic", logic::graph_to_level_json(logic::class_shell(h->g)));
        }
    } else {
      std::printf("%s: the project stays whole - a Blueprint runs in the interpreter\n", shell_path);
    }
    if (!write(shell_path, json::stringify(shell, 2) + "\n")) return 1;
    if (cook_path) {
      // (read as the program reads its project - game::from_json -, cooked; read back, they must be what was cooked)
      std::vector<game::ProgramBlueprint> bps, back;
      std::string why;
      if (const json::Value* list = shell.find("blueprints"); list && !game::blueprints_from_json(*list, bps, &why)) {
        std::fprintf(stderr, "--cook %s: the project's Blueprints do not read: %s\n", cook_path, why.c_str());
        return 1;
      }
      const std::string cooked = game::cook_blueprints(bps);
      bool same = game::blueprints_from_cooked(cooked, back, &why) && back.size() == bps.size() && game::cook_blueprints(back) == cooked;
      for (std::size_t k = 0; same && k < bps.size(); ++k)
        same = back[k].name == bps[k].name && back[k].folder == bps[k].folder && back[k].key == bps[k].key && back[k].logic == bps[k].logic;
      if (!same) {
        std::fprintf(stderr, "--cook %s: the cooked Blueprints do not read back as they were cooked%s%s\n", cook_path, why.empty() ? "" : ": ", why.c_str());
        return 1;
      }
      if (!write(cook_path, cooked)) return 1;
    }
  }
  std::printf("%s: %d of %zu Blueprint(s) as C++ classes", argv[2], classes, found.size());
  if (header_path) std::printf(" - %zu of them in %s, which the program calls (the project's) and the libraries they use", named.size(), header_path);
  std::printf("\n");
  return 0;
}
