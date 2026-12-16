// The Blueprints of a level and its project as C++ classes (kern/game/blueprint_classes.h): what tools/blueprint_cpp writes
// for the build and Kern Studio writes for a Blueprint changed in the editor - one place, the same text.
#include "kern/game/blueprint_classes.h"

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "kern/game/project.h"
#include "kern/logic/engine_libraries.h"
#include "kern/logic/logic.h"

namespace kern::game {

namespace {
/// printf's formatting into a string (what a refusal says, as the tool printed it).
std::string formatted(const char* format, ...) {
  va_list args;
  va_start(args, format);
  va_list again;
  va_copy(again, args);
  const int n = std::vsnprintf(nullptr, 0, format, args);
  va_end(args);
  std::string text(n > 0 ? static_cast<std::size_t>(n) : 0, '\0');
  if (n > 0) std::vsnprintf(text.data(), text.size() + 1, format, again);
  va_end(again);
  while (!text.empty() && text.back() == '\n') text.pop_back();
  return text;
}
}  // namespace

BlueprintClasses blueprint_classes(const BlueprintClassesOf& of) {
  BlueprintClasses r;
  // (refused: nothing written but why - the first reason)
  auto fail = [&r](std::string why) -> BlueprintClasses {
    if (r.error.empty()) r.error = std::move(why);
    BlueprintClasses refused;
    refused.error = r.error;
    return refused;
  };
  if (!of.level) return fail("no level");
  const char* header_path = of.header_path.empty() ? nullptr : of.header_path.c_str();
  const bool classes_only = of.classes_only;
  const bool jobs = of.jobs;
  std::set<std::string> only = of.only;
  std::string why;   // (what keeps a Blueprint from its class)
  // (owner as the file says it, the name the others use it by, the graph)
  struct Found {
    std::string owner, name;
    const json::Value* graph;
  };
  std::vector<Found> found;
  std::set<std::string> called;  // (the Blueprints whose classes the program calls: the project's)
  std::set<std::string> named_too;  // (and those named after the header, wherever they stand)
  if (header_path)
    for (const std::string& n : of.named_too) named_too.insert(n), called.insert(n);
  if (const json::Value* g = of.level->find("logic"); g && g->is_object()) found.push_back({"the level", "Level", g});
  std::map<std::string, std::string> where;  // (a name: where it stands - a name stands once, in the level or in the project)
  auto take = [&](const json::Value& a, const json::Value* g, const std::string& owner, bool program) {
    const std::string n = a["name"].as_string();
    if (!g || !g->is_object()) return true;
    if (where.count(n)) {
      fail(formatted("%s: the Blueprint %s stands as %s and as %s - rename one (kern/docs/project.md 5.)\n", of.level_path.c_str(), n.c_str(), where[n].c_str(), owner.c_str()));
      return false;
    }
    where[n] = owner;
    found.push_back({owner, n, g});
    if (header_path && program) called.insert(n);
    named_too.erase(n);
    return true;
  };
  for (const json::Value& a : (*of.level)["actors"].items())
    if (!take(a, a["components"].find("logic"), "actor \"" + a["name"].as_string() + "\"", false)) return r;
  if (of.project)
    for (const json::Value& b : (*of.project)["blueprints"].items())
      if (!take(b, b.find("logic"), "the project's Blueprint \"" + b["name"].as_string() + "\"", true)) return r;
  if (header_path && called.empty()) {
    return fail(formatted("%s: no Blueprint the program calls as its class - its classes are the project's Blueprints (--project <name.kproject>), and those named after %s\n", of.level_path.c_str(), header_path));
  }

  std::string name = of.level_path;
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
    glue_stem = of.glue_path;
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
      return fail(formatted("%s: the Blueprint of %s: %s\n", of.level_path.c_str(), owner.c_str(), error.c_str()));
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
        return fail(formatted("%s: the Blueprint of %s is called like the engine's library %s - the engine's libraries are the engine's, a level does not hold them\n",
                     of.level_path.c_str(), h.owner.c_str(), h.name.c_str()));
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
        return fail(formatted("%s: the Blueprint of %s: %s\n", of.level_path.c_str(), h.owner.c_str(), why.c_str()));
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
        return fail(formatted("%s: no actor %s with a Blueprint\n", of.level_path.c_str(), next.c_str()));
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
    // (a class the program has already - in a module of classes loaded before - was judged when it was written: it is
    // declared below, and only its graph with its libraries is needed, for the name of its namespace)
    const bool declared = of.declared && !to_header && of.declared(logic::blueprint_key(g, all));
    if (declared && !logic::link(g, all, whole, &why)) {
      return fail(formatted("%s: the Blueprint of %s: %s\n", of.level_path.c_str(), owner.c_str(), why.c_str()));
    }
    if (!declared && (!logic::native_ready(g, &why) || !logic::link(g, all, whole, &why) || !logic::native_ready(whole, &why))) {
      // (asked for as a class, or the program calls it as its class, or the classes go into the editor - whose game's
      // Blueprints never run in the interpreter: docs/studio.md "Klassen" -: there must be one)
      if (classes_only || to_header || of.loadable) {
        return fail(formatted("%s: the Blueprint of %s %s: %s\n", of.level_path.c_str(), owner.c_str(), to_header ? "is called by the program as its class, but it has none" : "has no class", why.c_str()));
      }
      out += ": runs in the interpreter -\n// " + why + "\n";
      every_class = false;
      continue;
    }
    // (a class is the Blueprint as the engine's rules have it: the runtime trusts the class of the same graph and does not
    // check it again when it runs it - logic::Runtime::add -, so a graph the rules refuse gets none; it is refused here)
    if (!declared) {
      std::string refused;
      for (const logic::Issue& i : logic::check(whole))
        if (i.error) refused += (refused.empty() ? "" : "; ") + i.text + (i.node ? " (node " + std::to_string(i.node) + ")" : "");
      if (!refused.empty()) {
        return fail(formatted("%s: the Blueprint of %s breaks the rules of the language, it gets no class: %s\n", of.level_path.c_str(), owner.c_str(), refused.c_str()));
      }
    }
    std::string uses;
    for (const std::string& used : g.uses) {
      if (!classes_of.count(used)) why = "its library " + used + " is not written as a class";
      else uses += "using " + used + " = " + classes_of[used] + ";\n";
    }
    if (std::any_of(g.uses.begin(), g.uses.end(), [&](const std::string& used) { return !classes_of.count(used); })) {
      if (to_header || of.loadable) {
        return fail(formatted("%s: the Blueprint of %s %s, but %s\n", of.level_path.c_str(), owner.c_str(), to_header ? "is called by the program as its class" : "has no class", why.c_str()));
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
    // (a class the program has already: declared, how its structs are held its only glue; the module this text becomes
    // calls it where it is)
    std::vector<std::string> defined;
    std::string declared_text;   // (to_cpp_declared's text of a class written whole: only its functions are wanted)
    if (declared) {
      if (!logic::to_cpp_declared(g, cls, code, nullptr, &error) || !logic::native_glue(g, cls, glue, &error, logic::library(), space, all, true)) {
        return fail(formatted("%s: the Blueprint of %s: %s\n", of.level_path.c_str(), owner.c_str(), error.c_str()));
      }
      ++r.declared;
    } else if (!logic::to_cpp(g, cls, code, &error) || !logic::native_glue(g, cls, glue, &error, logic::library(), space, all, classes_only, jobs) ||
               (of.loadable && !logic::to_cpp_declared(g, cls, declared_text, &defined, &error))) {
      return fail(formatted("%s: the Blueprint of %s: %s\n", of.level_path.c_str(), owner.c_str(), error.c_str()));
    }
    // (in a module of classes: every member function of the class kept - out of line, and visible with the class, below)
    if (!defined.empty()) {
      glue += "\n// (each function of the class kept out of line: a module of classes compiled after this one calls it here)\nnamespace {\n";
      for (std::size_t k = 0; k < defined.size(); ++k)
        glue += "[[gnu::used]] constexpr auto kern_keep_" + std::to_string(k) + " = &" + cls + "::" + defined[k] + ";\n";
      glue += "}  // namespace\n";
    }
    if (to_header) {  // (the class in the header, its glue here)
      // How its structs are held as values (kern::logic::detail::Held) goes with the class into the header: every file of
      // the program that includes it compiles the class's functions, and those that hand a struct to a node of the engine
      // need it there. The glue here has it no more (each specialization once in the program).
      std::string held;
      if (!logic::native_glue(g, cls, held, &error, logic::library(), space, all, true)) {
        return fail(formatted("%s: the Blueprint of %s: %s\n", of.level_path.c_str(), owner.c_str(), error.c_str()));
      }
      if (!held.empty()) {
        const std::size_t at = glue.find(held);
        if (at == std::string::npos) {
          return fail(formatted("%s: the Blueprint of %s: its glue does not hold how its structs are held as values\n", of.level_path.c_str(), owner.c_str()));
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
      return fail(formatted("%s: no Blueprint %s (an actor's%s)\n", of.level_path.c_str(), c.c_str(), of.project ? " or the project's" : ""));
    }
    for (const std::string& c : called)
      if (std::none_of(held.begin(), held.end(), [&](const Held& h) { return h.owner != "the level" && h.name == c; })) {
        return fail(formatted("%s: the Blueprint %s the program calls as its class is empty\n", of.level_path.c_str(), c.c_str()));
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

  if (of.shell) {
    // the project as the program built with these classes carries it: each of its Blueprints as its class_shell, with the
    // key its class is registered under (the same `all` as native_glue's) - or, where a Blueprint of the level or the
    // project runs in the interpreter, as it is (that one needs the whole graphs of the libraries it uses)
    if (!of.project) {
      return fail(std::string("--shell: without a project there is no project to write"));
    }
    json::Value shell = (*of.project);
    if (every_class) {
      logic::BlueprintKeys keys;
      if (json::Value* bps = shell.find("blueprints"); bps && bps->is_array())
        for (json::Value& b : bps->items()) {
          const std::string bname = b["name"].as_string();
          const auto h = std::find_if(held.begin(), held.end(), [&](const Held& x) { return x.owner.rfind("the project's Blueprint", 0) == 0 && x.name == bname; });
          if (h == held.end()) continue;   // (one without a graph: nothing to carry)
          const u64 key = logic::blueprint_key(h->g, all, &keys);
          if (!key) {
            return fail(formatted("--shell: the Blueprint %s: a library it uses is not there\n", bname.c_str()));
          }
          char hex[24];
          std::snprintf(hex, sizeof hex, "%016llx", static_cast<unsigned long long>(key));
          b.set("class", hex);
          b.set("logic", logic::graph_to_level_json(logic::class_shell(h->g)));
        }
    } else {
      r.shell_note = "the project stays whole - a Blueprint runs in the interpreter";
    }
    r.shell = json::stringify(shell, 2) + "\n";
    if (of.cook) {
      // (read as the program reads its project - game::from_json -, cooked; read back, they must be what was cooked)
      std::vector<game::ProgramBlueprint> bps, back;
      std::string why;
      if (const json::Value* list = shell.find("blueprints"); list && !game::blueprints_from_json(*list, bps, &why)) {
        return fail(formatted("--cook: the project's Blueprints do not read: %s", why.c_str()));
      }
      const std::string cooked = game::cook_blueprints(bps);
      bool same = game::blueprints_from_cooked(cooked, back, &why) && back.size() == bps.size() && game::cook_blueprints(back) == cooked;
      for (std::size_t k = 0; same && k < bps.size(); ++k)
        same = back[k].name == bps[k].name && back[k].folder == bps[k].folder && back[k].key == bps[k].key && back[k].logic == bps[k].logic;
      if (!same) {
        return fail(formatted("--cook: the cooked Blueprints do not read back as they were cooked%s%s", why.empty() ? "" : ": ", why.c_str()));
      }
      r.cooked = cooked;
    }
  }
  r.text = std::move(out);
  r.header = std::move(header);
  r.pieces = std::move(pieces);
  r.pieces_dir = std::move(pieces_dir);
  r.glue_stem = std::move(glue_stem);
  r.classes = classes;
  r.blueprints = found.size();
  r.called = named.size();
  return r;
}

}  // namespace kern::game
