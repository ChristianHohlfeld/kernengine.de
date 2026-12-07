// Kern Logic: the C++ notation of a Blueprint (docs/blueprint_cpp.md).
//
// A Blueprint and its C++ text are one thing in two notations. Shape works out, from the graph
// alone, what is written where: which steps are statements of which body, where paths meet
// again, which values are written in place and which get a name. Writer writes the text from
// that; Reader reads a text back into a graph. Both follow the same rules, one node at a time,
// so every node is named exactly once and in one way.
#include <algorithm>
#include <cctype>
#include <charconv>
#include <limits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <set>
#include <tuple>
#include <unordered_map>

#include "kern/logic/engine_libraries.h"
#include "kern/logic/logic.h"
#include "kern/logic/engine_api.h"
#include "kern/logic/nodes.h"

namespace kern::logic {

namespace {

// ---------------------------------------------------------------------------
// names and literals

const char* const kCppKeywords[] = {
    "alignas", "alignof", "and", "and_eq", "asm", "auto", "bitand", "bitor", "bool", "break", "case", "catch", "char", "char8_t", "char16_t", "char32_t", "class",
    "compl", "concept", "const", "consteval", "constexpr", "constinit", "const_cast", "continue", "co_await", "co_return", "co_yield", "decltype", "default",
    "delete", "do", "double", "dynamic_cast", "else", "enum", "explicit", "export", "extern", "false", "float", "for", "friend", "goto", "if", "inline", "int",
    "long", "mutable", "namespace", "new", "noexcept", "not", "not_eq", "nullptr", "operator", "or", "or_eq", "private", "protected", "public", "register",
    "reinterpret_cast", "requires", "return", "short", "signed", "sizeof", "static", "static_assert", "static_cast", "struct", "switch", "template", "this",
    "thread_local", "throw", "true", "try", "typedef", "typeid", "typename", "union", "unsigned", "using", "virtual", "void", "volatile", "wchar_t", "while",
    "xor", "xor_eq",
};
/// Names the notation itself uses inside a Blueprint's struct.
const char* const kOwnWords[] = {"i8", "i16", "i32", "i64", "u8", "u16", "u32", "u64", "f32", "f64", "Vector", "Vector2", "Text", "Actor", "List", "Fixed", "Callback", "callback", "Object", "loop", "machine", "entry", "detached", "kern"};

bool is_start(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
bool is_digit(char c) { return c >= '0' && c <= '9'; }
bool is_part(char c) { return is_start(c) || is_digit(c); }

bool cpp_keyword(std::string_view name) {
  for (const char* k : kCppKeywords) if (name == k) return true;
  return false;
}

/// "n12", "go12", "on12", "it12", "machine12": the names the notation gives nodes. Returns the
/// number (0: not such a name).
u32 numbered(std::string_view name, std::string_view prefix) {
  if (name.size() <= prefix.size() || name.substr(0, prefix.size()) != prefix) return 0;
  if (name[prefix.size()] == '0') return 0;  // (no leading zeros: one name per number)
  u64 v = 0;
  for (std::size_t i = prefix.size(); i < name.size(); ++i) {
    if (!is_digit(name[i])) return 0;
    v = v * 10 + static_cast<u64>(name[i] - '0');
    if (v > 999999999) return 0;
  }
  return static_cast<u32>(v);
}

/// A value type as the notation writes it: a number by its C++ name (bool, i8 ... u64, f32, f64), Vector, Text, Actor;
/// a list of one List<f32>.
std::string cpp_type(PinType t) {
  if (is_number(t)) return std::string(pin_type_name(t));
  if (is_list(t) && is_number(element_of(t))) return "List<" + std::string(pin_type_name(element_of(t))) + ">";
  switch (t) {
    case PinType::vector: return "Vector";
    case PinType::vector2: return "Vector2";
    case PinType::text: return "Text";
    case PinType::actor: return "Actor";
    case PinType::vector_list: return "List<Vector>";
    case PinType::vector2_list: return "List<Vector2>";
    case PinType::text_list: return "List<Text>";
    case PinType::actor_list: return "List<Actor>";
    default: return "void";
  }
}
/// A type as the notation writes it: Float, List<Text>; an enum or a struct by its name - Mode,
/// List<Mode>.
std::string cpp_type(const TypeRef& t) {
  if (t.type == PinType::object) return "Object<" + engine_class_cpp(t.of) + ">";  // (Object<kern::App>: kern/docs/engine_object.md)
  if (t.type == PinType::object_list) return (t.count ? "Fixed<" : "List<") + cpp_type(TypeRef{PinType::object, t.of}) + (t.count ? ", " + std::to_string(t.count) : std::string()) + ">";
  if (t.type == PinType::callback) {  // (Callback<Float(Float, Float)>, Callback<void(Int)>)
    const TypeRef r = callback_result(t);
    std::string s = "Callback<" + (r.type == PinType::exec ? std::string("void") : cpp_type(r)) + "(";
    const std::vector<TypeRef> in = callback_inputs(t);
    for (std::size_t k = 0; k < in.size(); ++k) s += (k ? ", " : "") + cpp_type(in[k]);
    return s + ")>";
  }
  // (a map, a set: Map<Int, List<Weapon>>, Set<Text>)
  if (t.type == PinType::map) return "Map<" + cpp_type(key_type(t)) + ", " + cpp_type(value_type(t)) + ">";
  if (t.type == PinType::set) return "Set<" + cpp_type(key_type(t)) + ">";
  // (a list of a fixed length, as a place is declared: Fixed<Float, 16>)
  if (t.count && is_list(t.type)) return "Fixed<" + cpp_type(TypeRef{element_of(t.type), t.of}) + ", " + std::to_string(t.count) + ">";
  if (element_of(t.type) != PinType::enumeration && element_of(t.type) != PinType::structure) return cpp_type(t.type);
  return is_list(t.type) ? "List<" + t.of + ">" : t.of;
}
/// A value type by its name (a list is List<that>).
bool type_of_cpp(std::string_view name, PinType& out) {
  for (u8 k = static_cast<u8>(PinType::boolean); k <= static_cast<u8>(PinType::actor); ++k)
    if (name == cpp_type(static_cast<PinType>(k))) { out = static_cast<PinType>(k); return true; }
  return false;
}

/// A node type as a C++ name: "math.add" is math_add.
std::string node_name(const std::string& type) {
  std::string r = type;
  for (char& c : r) if (c == '.') c = '_';
  return r;
}

/// A floating number as C++ writes it: the shortest text that reads back as the same number of its type (std::to_chars),
/// always with a point or an exponent - 0.5, 1.0, 1e+30 -, an f32 with its f: 0.5f. inf and NaN have no literal in C++:
/// std::numeric_limits<f32>::infinity(), -..., ::quiet_NaN().
template <class T> std::string floating_literal(T v) {
  const char* type = std::is_same_v<T, f32> ? "f32" : "f64";
  if (v != v) return std::string(std::signbit(v) ? "-" : "") + "std::numeric_limits<" + type + ">::quiet_NaN()";
  if (std::isinf(v)) return std::string(v < 0 ? "-" : "") + "std::numeric_limits<" + type + ">::infinity()";
  char b[64];
  const auto r = std::to_chars(b, b + sizeof b, v);
  std::string t(b, r.ptr);
  if (t.find_first_of(".en") == std::string::npos) t += ".0";
  return std::is_same_v<T, f32> ? t + "f" : t;
}
/// A number as C++ writes it, of its type: true, 7, -3, 18446744073709551615u (a u64 beyond what a long long holds
/// has its u), -9223372036854775807 - 1 (i64's smallest: no literal in C++), 0.5f, 0.5.
std::string number_literal(const Value& v) {
  if (v.type == PinType::boolean) return v.b ? "true" : "false";
  return with_number(v.type, [&](auto t) -> std::string {
    using T = typename decltype(t)::type;
    const T x = num::of_bits<T>(v.bits());
    if constexpr (num::Floating<T>) return floating_literal(x);
    else if constexpr (std::is_same_v<T, bool>) return x ? "true" : "false";
    else if constexpr (std::is_same_v<T, u64>) return std::to_string(x) + (x > static_cast<u64>(std::numeric_limits<i64>::max()) ? "u" : "");
    else if constexpr (std::is_same_v<T, i64>) return x == std::numeric_limits<i64>::min() ? std::string("-9223372036854775807 - 1") : std::to_string(x);
    else return std::to_string(x);
  });
}
/// The shortest text that reads back as the same float (a vector's components, places).
std::string f32_text(f32 v, bool whole_plain = false) {
  if (!std::isfinite(v)) v = 0;
  char b[48];
  if (v == std::floor(v) && std::fabs(v) < 1e7f) {
    std::snprintf(b, sizeof b, whole_plain ? "%.0f" : "%.1f", static_cast<f64>(v));
    if (std::strcmp(b, "-0") == 0) return "0";
    return b;
  }
  for (int digits = 1; digits <= 9; ++digits) {
    std::snprintf(b, sizeof b, "%.*g", digits, static_cast<f64>(v));
    if (static_cast<f32>(std::strtod(b, nullptr)) == v) break;
  }
  std::string r = b;
  if (r.find_first_of(".e") == std::string::npos) r += ".0";
  return r;
}
/// A place on the canvas (px): whole numbers as they are.
std::string place(f32 v) { return f32_text(v, true); }

std::string text_literal(const std::string& s) {
  std::string r = "\"";
  for (unsigned char c : s) {
    if (c == '"') r += "\\\"";
    else if (c == '\\') r += "\\\\";
    else if (c == '\n') r += "\\n";
    else if (c == '\t') r += "\\t";
    else if (c == '\r') r += "\\r";
    else if (c < 0x20 || c == 0x7f) {
      char b[8];
      std::snprintf(b, sizeof b, "\\%03o", c);
      r += b;
    } else r += static_cast<char>(c);
  }
  return r + "\"";
}
std::string literal(const Value& v) {
  if (is_number(v.type)) return number_literal(v);
  switch (v.type) {
    case PinType::vector: return "Vector{" + f32_text(v.v.x) + ", " + f32_text(v.v.y) + ", " + f32_text(v.v.z) + "}";
    case PinType::vector2: return "Vector2{" + f32_text(v.v.x) + ", " + f32_text(v.v.y) + "}";
    case PinType::text: return text_literal(v.s);
    case PinType::actor: return "Actor{}";  // (none: the one actor a text writes out - check refuses another)
    default: break;
  }
  if (!is_list(v.type)) return "0";
  // a list: List<Float>{1.0, 2.5}
  std::string r = std::string(cpp_type(v.type)) + "{";
  for (std::size_t k = 0, n = v.size(); k < n; ++k) r += (k ? ", " : "") + literal(v.item(k));
  return r + "}";
}
/// A value as the notation writes it, where it may be an enum's or a struct's: `of` says which,
/// `g` has its declaration - Mode::Open, List<Mode>{Mode::Closed, Mode::Open}; a struct with
/// every field, in their order: Weapon{"Knife", Kind::Melee, 25.0}.
std::string literal(const Value& v, const std::string& of, const Graph& g, std::size_t depth = 0);
/// The same for what a place is declared as: a list of a fixed length is written with its type,
/// Fixed<Float, 3>{0.0, 0.0, 1.0} - its entries up to the last that is not the zero of their type
/// (logic::said): what it does not say is zero, as in C++ - a buffer of 24000 zeros is
/// Fixed<Float, 24000>{}.
std::string literal(const Value& v, const TypeRef& declared, const Graph& g, std::size_t depth = 0) {
  if (is_keyed(declared.type)) return literal(v, declared.of, g, depth);
  if (!declared.count || !is_list(declared.type) || v.type != declared.type) return literal(v, declared.of, g, depth);
  const TypeRef item{element_of(declared.type), declared.of};
  std::string r = cpp_type(declared) + "{";
  for (std::size_t k = 0, entries = said(v, declared, g); k < entries; ++k) r += (k ? ", " : "") + literal(v.item(k), item, g, depth);
  return r + "}";
}
std::string literal(const Value& v, const std::string& of, const Graph& g, std::size_t depth) {
  if (v.type == PinType::callback) return cpp_type(TypeRef{PinType::callback, of}) + "{}";  // (unbound: what a place of one holds until it is set)
  if (v.type == PinType::object) return cpp_type(TypeRef{PinType::object, of}) + "{}";  // (no object: the one a text writes out)
  if (v.type == PinType::object_list) {  // (List<Object<kern::App>>{Object<kern::App>{}, ...}: no objects in it a text could write)
    std::string r = cpp_type(TypeRef{PinType::object_list, of}) + "{";
    for (std::size_t k = 0, n = v.size(); k < n; ++k) r += (k ? ", " : "") + literal(v.item(k), of, g, depth);
    return r + "}";
  }
  if (is_keyed(v.type)) {
    // a map: Map<Int, Float>{{1, 2.5}, {3, 4.0}} - its entries in their order; a set: Set<Int>{1, 3}
    const TypeRef t{v.type, of}, key = key_type(t), value = v.type == PinType::map ? value_type(t) : TypeRef{};
    std::string r = cpp_type(t) + "{";
    for (std::size_t k = 0, n = v.size(); k < n; ++k) {
      const std::string kt = literal(key_value(v.keyed().key_at(k), key.type), key, g, depth);
      r += (k ? ", " : "") + (v.type == PinType::map ? "{" + kt + ", " + literal(v.keyed().value_at(k), value, g, depth) + "}" : kt);
    }
    return r + "}";
  }
  if (element_of(v.type) == PinType::structure) {
    const StructType* s = depth < g.structs.size() ? g.structure(of) : nullptr;  // (a struct holds structs declared above it: no deeper than there are structs)
    auto one = [&](const Value& x) {
      std::string r = of + "{";
      for (std::size_t k = 0; s && k < s->fields.size(); ++k) r += (k ? ", " : "") + literal(field_of(x, *s, k, g), s->fields[k].type, g, depth + 1);
      return r + "}";
    };
    if (v.type == PinType::structure) return one(v);
    std::string r = "List<" + of + ">{";
    for (std::size_t k = 0, n = v.size(); k < n; ++k) r += (k ? ", " : "") + one(v.item(k));
    return r + "}";
  }
  if (element_of(v.type) != PinType::enumeration) return literal(v);
  const EnumType* e = g.enumeration(of);
  auto one = [&](i64 index) { return of + "::" + (e && enums::is_value(e->values.size(), index) ? e->values[static_cast<std::size_t>(index)] : std::string("_") + std::to_string(index)); };
  if (v.type == PinType::enumeration) return one(v.i);
  std::string r = "List<" + of + ">{";
  for (std::size_t k = 0, n = v.size(); k < n; ++k) r += (k ? ", " : "") + one(v.item(k).i);
  return r + "}";
}
/// The settings of a node as they stand behind its function's name: <"smooth">. A setting that
/// names a variable is not among them - the variable itself is the call's first value.
/// A setting that names a type is that type: logic_select<Float>, list_make<Text, "2">.
/// A setting that names a function of the Blueprint is that member function: &Board::Before, and
/// nullptr where it names none (`cls`: the name of the Blueprint's class in the text).
std::string settings_of(const NodeDef& def, const Node& n, const Graph& g, const std::string& cls = {}) {
  std::string r;
  for (std::size_t k = 0; k < def.params.size(); ++k) {
    const ParamDef& pd = def.params[k];
    if (pd.kind == ParamDef::Kind::variable || pd.kind == ParamDef::Kind::scope || pd.kind == ParamDef::Kind::path) continue;
    const std::string value = n.param(pd.key, pd.def);
    if (pd.kind == ParamDef::Kind::function) {
      r += (r.empty() ? "<" : ", ") + (value.empty() ? std::string("nullptr") : "&" + cls + "::" + value);
      continue;
    }
    // (a struct and one of its fields are one setting, as C++ names a field: &Weapon::Name)
    if (pd.kind == ParamDef::Kind::type && pd.structs_only && k + 1 < def.params.size() && def.params[k + 1].kind == ParamDef::Kind::field) {
      r += (r.empty() ? "<&" : ", &") + value + "::" + n.param(def.params[k + 1].key, def.params[k + 1].def);
      ++k;
      continue;
    }
    if (pd.engine_class) {  // (a class of the engine: its C++ type - func_engine_object<kern::App>)
      r += (r.empty() ? "<" : ", ") + engine_class_cpp(value);
      continue;
    }
    TypeRef type;
    r += (r.empty() ? "<" : ", ") + (pd.kind == ParamDef::Kind::type && type_from_text(value, g, type) ? cpp_type(type) : text_literal(value));
  }
  return r.empty() ? r : r + ">";
}
/// Does a node of this kind name a place (a variable and a path from it: ParamDef::Kind::path)?
/// Does the node run a function of the Blueprint that a setting names (Sort List's Order)? Its call
/// then begins with the object the function runs on: list_sort<&Board::Before>(*this, Scores).
bool runs_function(const NodeDef& def, const Node& n) {
  if (def.type.rfind("func.", 0) == 0) return false;   // (a call is written as the function's own call)
  for (const ParamDef& pd : def.params)
    if (pd.kind == ParamDef::Kind::function && !n.param(pd.key, pd.def).empty()) return true;
  return false;
}
bool names_place(const NodeDef& def) {
  for (const ParamDef& pd : def.params)
    if (pd.kind == ParamDef::Kind::path) return true;
  return false;
}
/// The variables a node's settings name, in their order.
std::vector<std::string> variables_of(const NodeDef& def, const Node& n) {
  std::vector<std::string> r;
  for (const ParamDef& pd : def.params)
    if (pd.kind == ParamDef::Kind::variable) r.push_back(n.param(pd.key, pd.def));
  return r;
}

// ---------------------------------------------------------------------------
// the graph as the notation sees it

/// How a step is written.
enum class Form : u8 {
  none,        // a value or an event: no statement
  plain,       // call;                         the path goes on
  end,         // call;                         the path ends (no exec output)
  test,        // if (call) { }                 one exec output it may not take
  choice,      // switch (call) { case k: }     several exec outputs
  branch,      // if (value) { } else { }       flow.branch
  sequence,    // { } { }                       flow.sequence
  loop,        // for (auto it = call; it.next();) { }
  loop_while,  // while (loop(value)) { }       flow.while
  latent,      // call(..., [this] { });        what follows runs later
  give,        // return {values};              func.return
};

constexpr int kNowhere = -1, kMember = -2;
enum CtxKind : int { kCallable, kGo, kLatent, kDetached };

struct Info {
  const Node* node = nullptr;
  const NodeDef* def = nullptr;
  std::vector<PinDef> in, out;
  std::vector<std::pair<int, int>> src;      // per input: the output it reads (node, output) or (-1, -1)
  std::vector<std::pair<int, int>> dst;      // per exec output (ordinal): the input it leads to (node, input) or (-1, -1)
  std::vector<std::pair<int, int>> readers;  // data wires leaving: (node, input)
  std::vector<int> exec_in, exec_out, data_in, data_out;  // pin indices by kind, in order
  int entered = 0;           // exec wires arriving
  bool other_entry = false;  // one of them through an exec input that is not the first
  bool pure = false, event = false;
  Form form = Form::none;
  bool root = false;         // a step no single wire leads to through its first exec input
  bool merged = false;       // a root that is written where the paths of a branching step meet again
  bool own = false;          // a step written as its own method go<id>
  bool named = false;        // a value several inputs read: it has the name n<id>
  bool decided = false, seen = false, on_path = false;
  int merge = -1;            // branching steps: the step their paths meet at (written after them)
  bool guard = false;        // a Branch whose True path always returns: its False path is written after it
  int place = kNowhere;      // the body (context) its text stands in
  bool member = false;       // it has a member n<id>: outputs read elsewhere, or memory
  int local_in = -1;         // a step of a function whose n<id> is a local of the function's method: the entry
  bool kept() const { return member || local_in >= 0; }  // it has its n<id> (a member or a local)
};

/// An exec output a list of statements leaves through: wired to `target`, or to nothing (-1). kOn:
/// no exec output at all - the graph's path has ended there (after a wait, a Sequence, a step
/// without exec output), but C++ goes on with the next statement.
struct Tail { int node, ordinal, target; };
constexpr int kOn = -2;

struct Shape {
  const Graph& g;
  const Library& lib;
  std::vector<Info> n;
  std::vector<int> by_id;                  // node indices by node id
  std::unordered_map<u32, int> index;
  std::vector<std::pair<int, int>> ctx;    // (kind, owner node)
  int detached = kNowhere;
  std::string error;
  u32 error_node = 0;

  /// The calls that give a function that may run handlers an entry of a list of any length (places_ok): call node ->
  /// (the reference input's prefix, the entries of its path in such a list, by their place) - the Writer checks them (held).
  std::map<int, std::vector<std::pair<std::string, std::vector<std::size_t>>>> held_calls;

  Shape(const Graph& graph, const Library& library) : g(graph), lib(library) {}

  Info& at(int i) { return n[static_cast<std::size_t>(i)]; }
  const Info& at(int i) const { return n[static_cast<std::size_t>(i)]; }
  bool fail(const std::string& why, int node = -1) {
    if (error.empty()) {
      error = why;
      error_node = node >= 0 ? at(node).node->id : 0;
    }
    return false;
  }
  std::string title(int i) const { return lib.title(*at(i).node) + " (node " + std::to_string(at(i).node->id) + ")"; }
  int new_ctx(int kind, int owner) {
    ctx.push_back({kind, owner});
    return static_cast<int>(ctx.size()) - 1;
  }

  /// The exec outputs the statements from `x` on leave through; decides, on the way, where the
  /// paths of branching steps meet again.
  std::vector<Tail> tails(int x) {
    std::vector<int> walked;
    std::vector<Tail> result;
    for (;;) {
      at(x).seen = at(x).on_path = true;
      walked.push_back(x);
      const Form form = at(x).form;
      const std::size_t outs = at(x).exec_out.size();
      auto arm = [&](std::size_t k, std::vector<Tail>& into) {
        const int t = at(x).dst[k].first;
        if (t < 0) into.push_back({x, static_cast<int>(k), -1});
        else if (!at(t).root) {
          std::vector<Tail> v = tails(t);
          into.insert(into.end(), v.begin(), v.end());
        } else into.push_back({x, static_cast<int>(k), t});
      };
      auto inner = [&](std::size_t k) {  // a body: what leaves it stays inside
        std::vector<Tail> drop;
        arm(k, drop);
      };
      int next = -1;
      if (form == Form::plain || (at(x).event && outs > 0)) {
        next = 0;  // (an event: its chain starts at its one exec output)
      } else if (form == Form::loop || form == Form::loop_while) {
        inner(0);
        for (std::size_t k = 2; k < outs; ++k) inner(k);
        if (outs > 1) next = 1;
        else result.push_back({x, -1, kOn});
      } else if (form == Form::latent || form == Form::sequence) {
        for (std::size_t k = 0; k < outs; ++k) inner(k);
        result.push_back({x, -1, kOn});
      } else if (form == Form::end) {
        result.push_back({x, -1, kOn});
      } else if (form == Form::branch || form == Form::choice || form == Form::test) {
        std::vector<Tail> t;
        bool first_returns = false;  // (every way through the first path ends in a return)
        for (std::size_t k = 0; k < outs; ++k) {
          arm(k, t);
          if (k == 0) first_returns = t.empty();
        }
        if (!at(x).decided) {
          at(x).decided = true;
          int m = t.size() >= 2 ? t[0].target : -1;
          for (const Tail& e : t) if (e.target != m) m = -1;
          if (m >= 0 && !at(m).on_path && !at(m).other_entry && !at(m).merged && at(m).entered == static_cast<int>(t.size())) {
            at(x).merge = m;
            at(m).merged = true;
          } else if (form == Form::branch && first_returns && at(x).dst[0].first >= 0 && at(x).dst[1].first >= 0) {
            at(x).guard = true;
          }
        }
        if (at(x).merge >= 0) {
          x = at(x).merge;
          continue;
        }
        result = std::move(t);
      }
      if (next < 0) break;
      const int t = at(x).dst[static_cast<std::size_t>(next)].first;
      if (t < 0) { result.push_back({x, next, -1}); break; }
      if (at(t).root) { result.push_back({x, next, t}); break; }
      x = t;
    }
    for (int w : walked) at(w).on_path = false;
    return result;
  }

  /// Places everything the exec wires lead to from `start` (which stands in `c`).
  void walk(int start, int c) {
    std::vector<std::pair<int, int>> todo{{start, c}};
    while (!todo.empty()) {
      const auto [x, cx] = todo.back();
      todo.pop_back();
      for (std::size_t k = at(x).exec_out.size(); k-- > 0;) {
        const int t = at(x).dst[k].first;
        if (t < 0) continue;
        Info& T = at(t);
        if (T.own || T.place != kNowhere) continue;
        // What follows a latent node runs later, from the scheduler: a body of its own.
        T.place = at(x).form == Form::latent ? new_ctx(kLatent, x) : cx;
        todo.push_back({t, T.place});
      }
    }
  }

  /// Where the text that reads a value stands: a step in its body, a value where its one reader
  /// stands; a value several bodies read is a member (kMember).
  int place_of(int x) {
    Info& X = at(x);
    if (!X.pure || X.place != kNowhere) return X.place;
    if (X.readers.empty()) return X.place = detached;
    int where = kNowhere;
    for (const auto& r : X.readers) {
      const int p = place_of(r.first);
      if (where == kNowhere) where = p;
      else if (where != p) where = kMember;
    }
    return X.place = where;
  }

  Form form_of(const Info& x) const {
    if (x.pure || x.event) return Form::none;
    const std::string& t = x.def->type;
    if (t == "func.return") return Form::give;
    if (t == "flow.branch") return Form::branch;
    if (t == "flow.sequence") return Form::sequence;
    if (t == "flow.while") return Form::loop_while;
    if (x.def->latent) return Form::latent;
    if (x.def->loop && !x.exec_out.empty()) return Form::loop;
    if (x.exec_out.empty()) return Form::end;
    if (x.exec_out.size() >= 2 || t == "flow.switch_enum") return Form::choice;
    return x.def->kind == NodeKind::flow ? Form::test : Form::plain;
  }

  bool build() {
    n.resize(g.nodes.size());
    for (std::size_t i = 0; i < g.nodes.size(); ++i) {
      Info& x = n[i];
      x.node = &g.nodes[i];
      x.def = lib.find(x.node->type);
      if (!x.def) return fail("node " + std::to_string(x.node->id) + " has the unknown type \"" + x.node->type + "\"");
      if (x.node->id == 0) return fail("a node has no id");
      if (index.count(x.node->id)) return fail("node id " + std::to_string(x.node->id) + " is used twice");
      index[x.node->id] = static_cast<int>(i);
      by_id.push_back(static_cast<int>(i));
      lib.pins(*x.node, g, x.in, x.out);
      for (std::size_t k = 0; k < x.in.size(); ++k) (x.in[k].type == PinType::exec ? x.exec_in : x.data_in).push_back(static_cast<int>(k));
      for (std::size_t k = 0; k < x.out.size(); ++k) (x.out[k].type == PinType::exec ? x.exec_out : x.data_out).push_back(static_cast<int>(k));
      x.src.assign(x.in.size(), {-1, -1});
      x.dst.assign(x.exec_out.size(), {-1, -1});
      x.pure = x.def->kind == NodeKind::pure;
      x.event = x.def->kind == NodeKind::event;
      x.form = form_of(x);
    }
    std::sort(by_id.begin(), by_id.end(), [&](int a, int b) { return at(a).node->id < at(b).node->id; });
    for (const Link& l : g.links) {
      auto fi = index.find(l.from), ti = index.find(l.to);
      if (fi == index.end() || ti == index.end()) return fail("a wire leads to a node that is not there");
      Info& from = at(fi->second);
      Info& to = at(ti->second);
      int o = -1, i = -1;
      for (std::size_t k = 0; k < from.out.size(); ++k) if (from.out[k].id == l.out) o = static_cast<int>(k);
      for (std::size_t k = 0; k < to.in.size(); ++k) if (to.in[k].id == l.in) i = static_cast<int>(k);
      if (o < 0 || i < 0) return fail("a wire of " + title(ti->second) + " connects a pin that does not exist (" + l.out + " -> " + l.in + ")", ti->second);
      const bool exec = from.out[static_cast<std::size_t>(o)].type == PinType::exec;
      if (exec != (to.in[static_cast<std::size_t>(i)].type == PinType::exec)) return fail("an exec wire of " + title(ti->second) + " is connected to a data pin", ti->second);
      if (exec) {
        const std::size_t ordinal = static_cast<std::size_t>(std::find(from.exec_out.begin(), from.exec_out.end(), o) - from.exec_out.begin());
        if (from.dst[ordinal].first >= 0)
          return fail("the exec output \"" + l.out + "\" of " + title(fi->second) + " has more than one wire: a Sequence runs several things one after the other", fi->second);
        from.dst[ordinal] = {ti->second, i};
        ++to.entered;
        if (i != to.exec_in.front()) to.other_entry = true;
      } else {
        if (to.src[static_cast<std::size_t>(i)].first >= 0) return fail("the input \"" + l.in + "\" of " + title(ti->second) + " has more than one wire", ti->second);
        if (!fits({from.out[static_cast<std::size_t>(o)].type, from.out[static_cast<std::size_t>(o)].of}, {to.in[static_cast<std::size_t>(i)].type, to.in[static_cast<std::size_t>(i)].of}))
          return fail("a wire into \"" + l.in + "\" of " + title(ti->second) + " carries the wrong type", ti->second);
        to.src[static_cast<std::size_t>(i)] = {fi->second, o};
        from.readers.push_back({ti->second, i});
      }
    }
    if (!values_ok()) return false;
    // Steps: which ones a single wire leads to (written where that wire leaves), which ones are
    // written where paths meet again, which ones are methods of their own.
    for (Info& x : n) {
      if (x.pure || x.event) continue;
      x.root = x.entered != 1 || x.other_entry;
      if (x.form == Form::give && x.entered == 0) x.form = Form::end;  // (a Return nothing leads to: a call like any other)
    }
    for (int i : by_id) if (at(i).event) tails(i);
    for (int i : by_id) if (at(i).root) tails(i);
    for (int i : by_id) {
      // a circle of steps nothing leads into: its first step is a method
      Info& x = at(i);
      if (x.pure || x.event || x.seen) continue;
      x.root = true;
      tails(i);
    }
    for (Info& x : n) x.own = x.root && !x.merged;
    detached = new_ctx(kDetached, -1);
    for (int i : by_id)
      if (at(i).event) {
        at(i).place = new_ctx(kCallable, i);
        walk(i, at(i).place);
      }
    for (int i : by_id)
      if (at(i).own) {
        at(i).place = new_ctx(kGo, i);
        walk(i, at(i).place);
      }
    for (int i : by_id) place_of(i);
    // Members: what a step gives when it is read, what a node keeps between runs; an event's
    // or an entry's values when they are read outside its own body.
    for (Info& x : n) {
      if (x.pure) { x.member = x.def->memory; continue; }
      // (a node of the engine that binds a place: its member is the place - the nodes that name it read it
      // there, not by a wire)
      const EngineFunction* f = x.event ? nullptr : engine_function(x.def->type);
      if (!x.event) { x.member = !x.readers.empty() || x.def->memory || (f && f->place); continue; }
      for (const auto& r : x.readers)
        if (at(r.first).place != x.place) x.member = true;
    }
    locals();
    return rules();
  }

  /// What a step of a function gives - and what a loop of it keeps while it runs - is the call's
  /// own: a local of the function's method, as a value in C++ is, where every step that reads it
  /// stands on the function's own path after it (in the same call, nothing reads it before the
  /// step gave it). Else it stays a member: a value read in another body, after a wait, or where
  /// the step may not have run in this call (what the step gave in an earlier call).
  void locals() {
    for (int i : by_id) {
      Info& x = at(i);
      if (x.pure || x.event || x.place < 0 || ctx[static_cast<std::size_t>(x.place)].first != kCallable) continue;
      if (!(x.member && (!x.def->memory || x.def->loop))) continue;
      const int e = ctx[static_cast<std::size_t>(x.place)].second;
      if (e < 0 || at(e).def->type != "func.entry") continue;
      // the steps that read it, through the values that pass it on
      std::vector<int> users, todo;
      std::vector<u8> seen(n.size(), 0);
      bool here = true;
      for (const auto& r : x.readers) todo.push_back(r.first);
      while (here && !todo.empty()) {
        const int y = todo.back();
        todo.pop_back();
        if (seen[static_cast<std::size_t>(y)]) continue;
        seen[static_cast<std::size_t>(y)] = 1;
        if (at(y).place != x.place || y == i) here = false;
        else if (at(y).pure) for (const auto& r : at(y).readers) todo.push_back(r.first);
        else users.push_back(y);
      }
      if (!here) continue;
      // from the function's entry on, the paths that do not pass the step reach none of them (a loop gives
      // its values in its body: what follows Completed may read what it gave in an earlier call - a loop
      // that made no pass in this one)
      const bool loop = x.def->loop;
      std::vector<u8> reach(n.size(), 0);
      std::vector<int> walk{e};
      reach[static_cast<std::size_t>(e)] = 1;
      while (!walk.empty()) {
        const int y = walk.back();
        walk.pop_back();
        for (std::size_t k = 0; k < at(y).dst.size(); ++k) {
          const int t = at(y).dst[k].first;
          if (y == i && k == 0) continue;  // (its body: only through the loop)
          if (t < 0 || (t == i && !loop) || reach[static_cast<std::size_t>(t)] || at(t).place != x.place) continue;
          reach[static_cast<std::size_t>(t)] = 1;
          walk.push_back(t);
        }
      }
      bool after = true;
      for (int u : users) after = after && !reach[static_cast<std::size_t>(u)];
      if (!after) continue;
      x.member = false;
      x.local_in = e;
    }
  }

  /// Values: no circles; a value with memory (Random) is read by one input, and so is everything
  /// that passes it on - every read would be another number.
  bool values_ok() {
    std::vector<u8> mark(n.size(), 0), fresh(n.size(), 0);
    for (int start : by_id) {
      if (!at(start).pure || mark[static_cast<std::size_t>(start)]) continue;
      std::vector<std::pair<int, std::size_t>> stack{{start, 0}};  // depth first: (node, next input)
      mark[static_cast<std::size_t>(start)] = 1;
      while (!stack.empty()) {
        const int x = stack.back().first;
        const Info& X = at(x);
        if (stack.back().second < X.src.size()) {
          const int f = X.src[stack.back().second++].first;
          if (f < 0 || !at(f).pure) continue;
          if (mark[static_cast<std::size_t>(f)] == 1) return fail(title(f) + " depends on itself", f);
          if (mark[static_cast<std::size_t>(f)] == 0) {
            mark[static_cast<std::size_t>(f)] = 1;
            stack.push_back({f, 0});
          }
          continue;
        }
        bool is_fresh = X.def->memory;
        for (const auto& s : X.src) if (s.first >= 0 && at(s.first).pure && fresh[static_cast<std::size_t>(s.first)]) is_fresh = true;
        fresh[static_cast<std::size_t>(x)] = is_fresh ? 1 : 0;
        mark[static_cast<std::size_t>(x)] = 2;
        stack.pop_back();
      }
    }
    for (int i : by_id) {
      Info& x = at(i);
      if (!x.pure) continue;
      x.named = x.readers.size() >= 2;
      if (x.named && fresh[static_cast<std::size_t>(i)])
        return fail(title(i) + (x.def->memory ? " is" : " passes on a value that is") + " new on every read, and " + std::to_string(x.readers.size()) +
                        " inputs read it: each would get another one. Keep it in a variable (Set), or use one node per input.",
                    i);
    }
    return true;
  }

  const Function* function_of(int i) const { return g.function(at(i).node->param("function")); }

  /// The steps a step leads to that run before it is over (not what follows a wait), and whether
  /// the path goes on through them: through Reset, Open or Close of a node it does not.
  std::vector<std::pair<int, bool>> next_steps(int x) const {
    std::vector<std::pair<int, bool>> r;
    for (std::size_t k = 0; k < at(x).dst.size(); ++k) {
      const auto& d = at(x).dst[k];
      // (after a wait: later - except what a waiting node runs with the call itself, a Tween's Update)
      if (at(x).def->latent && static_cast<int>(k) >= at(x).def->now_outputs) continue;
      if (d.first < 0) continue;
      const Info& t = at(d.first);
      r.push_back({d.first, !(t.def->first_entry_only && d.second != t.exec_in.front())});
    }
    return r;
  }

  /// No path leads back into itself without a wait: steps are repeated by a loop node (in C++ a
  /// loop is a loop - a path back would be a method calling itself, deeper with every round).
  bool paths_ok() {
    std::vector<u8> mark(n.size(), 0);
    for (int start : by_id) {
      if (at(start).pure || mark[static_cast<std::size_t>(start)]) continue;
      std::vector<std::pair<int, std::size_t>> stack{{start, 0}};  // depth first: (step, next exec output)
      mark[static_cast<std::size_t>(start)] = 1;
      while (!stack.empty()) {
        const int x = stack.back().first;
        const std::vector<std::pair<int, bool>> next = next_steps(x);
        if (stack.back().second < next.size()) {
          const auto [t, on] = next[stack.back().second++];
          if (!on) continue;  // (the path ends in that node: a Gate closing itself is no way back)
          if (mark[static_cast<std::size_t>(t)] == 1)
            return fail("the path from " + title(x) + " leads back to " + title(t) + " without a wait: a While Loop or For Loop repeats steps", x);
          if (mark[static_cast<std::size_t>(t)] == 0) {
            mark[static_cast<std::size_t>(t)] = 1;
            stack.push_back({t, 0});
          }
          continue;
        }
        mark[static_cast<std::size_t>(x)] = 2;
        stack.pop_back();
      }
    }
    return true;
  }

  /// Functions: one may call itself, directly or through others, as a step (each call has its own
  /// values - not one read as a value: a value has no circles), and
  /// one that is read as a value only computes - how often and in which order values are read
  /// then makes no difference.
  bool functions_ok() {
    const std::size_t count = g.functions.size();
    auto index_of = [&](const std::string& name) {
      for (std::size_t f = 0; f < count; ++f) if (g.functions[f].name == name) return static_cast<int>(f);
      return -1;
    };
    std::vector<std::vector<int>> steps(count);                   // per function: its steps before any wait
    std::vector<std::vector<std::pair<int, int>>> calls(count);   // per function: (the function called, the node that calls)
    std::vector<u8> value(count, 0);
    for (std::size_t f = 0; f < count; ++f) value[f] = g.functions[f].pure ? 1 : 0;
    for (int i : by_id) {
      if (at(i).def->type == "func.pure")
        if (const int f = index_of(at(i).node->param("function")); f >= 0) value[static_cast<std::size_t>(f)] = 1;
      if (at(i).def->type != "func.entry") continue;
      const int f = index_of(at(i).node->param("function"));
      if (f < 0) continue;
      std::vector<u8> seen(n.size(), 0);  // 1: it runs in the function (its values are read), 2: and the path goes on through it
      std::vector<std::pair<int, bool>> todo{{i, true}};
      while (!todo.empty()) {
        const auto [x, on] = todo.back();
        todo.pop_back();
        u8& state = seen[static_cast<std::size_t>(x)];
        const u8 want = on ? 3 : 1;
        if ((state & want) == want) continue;
        const bool first = state == 0;
        state |= want;
        if (first) {
          const std::string& t = at(x).def->type;
          if (t == "func.call" || t == "func.pure")
            if (const int callee = index_of(at(x).node->param("function")); callee >= 0) calls[static_cast<std::size_t>(f)].push_back({callee, x});
          for (const auto& src : at(x).src)  // the values it reads
            if (src.first >= 0 && at(src.first).pure) todo.push_back({src.first, true});
          if (!at(x).pure && x != i) steps[static_cast<std::size_t>(f)].push_back(x);
        }
        if (at(x).pure || !on) continue;  // (closing a Gate is something the function does - but nothing after it)
        for (const auto& next : next_steps(x)) todo.push_back(next);
      }
    }
    // Functions that call themselves, directly or through others: a call like any other, each
    // with its own values (in the class a method's parameters and locals; in the interpreter and
    // the JIT a frame of its own, at most Runtime::kCallsDeep calls one in another). The circles
    // (strongly connected parts of the calls; Tarjan's way, without recursion):
    std::vector<int> circle(count, -1), index(count, -1), low(count, 0);
    {
      std::vector<int> held;
      std::vector<u8> on(count, 0);
      int next = 0, circles = 0;
      for (std::size_t start = 0; start < count; ++start) {
        if (index[start] >= 0) continue;
        std::vector<std::pair<std::size_t, std::size_t>> walk{{start, 0}};
        index[start] = low[start] = next++;
        held.push_back(static_cast<int>(start));
        on[start] = 1;
        while (!walk.empty()) {
          const std::size_t f = walk.back().first;
          if (walk.back().second < calls[f].size()) {
            const std::size_t c = static_cast<std::size_t>(calls[f][walk.back().second++].first);
            if (index[c] < 0) {
              index[c] = low[c] = next++;
              held.push_back(static_cast<int>(c));
              on[c] = 1;
              walk.push_back({c, 0});
            } else if (on[c]) {
              low[f] = std::min(low[f], index[c]);
            }
            continue;
          }
          walk.pop_back();
          if (!walk.empty()) low[walk.back().first] = std::min(low[walk.back().first], low[f]);
          if (low[f] != index[f]) continue;
          std::vector<int> part;
          for (int x = -1; x != static_cast<int>(f);) {
            x = held.back();
            held.pop_back();
            on[static_cast<std::size_t>(x)] = 0;
            part.push_back(x);
          }
          bool self = false;
          for (const auto& c : calls[f]) self = self || c.first == static_cast<int>(f);
          if (part.size() > 1 || self) {
            for (int x : part) circle[static_cast<std::size_t>(x)] = circles;
            ++circles;
          }
        }
      }
    }
    // the inputs by reference come first: an input by value is written with its default, and in
    // C++ every input after one with a default has one
    for (const Function& f : g.functions)
      if (const FunctionPin* early = input_before_reference(f)) return fail(input_order_problem(f, *early), -1);
    // a function read as a value only computes; so does every function it calls
    std::vector<int> todo;
    std::vector<std::string> because(count);
    for (std::size_t f = 0; f < count; ++f)
      if (value[f]) {
        todo.push_back(static_cast<int>(f));
        because[f] = "function \"" + g.functions[f].name + "\" is read as a value, so it only computes";
      }
    while (!todo.empty()) {
      const std::size_t f = static_cast<std::size_t>(todo.back());
      todo.pop_back();
      for (int x : steps[f]) {
        const NodeDef& d = *at(x).def;
        if (d.type == "func.call") {
          const int callee = index_of(at(x).node->param("function"));
          if (callee >= 0 && !value[static_cast<std::size_t>(callee)]) {
            value[static_cast<std::size_t>(callee)] = 1;
            because[static_cast<std::size_t>(callee)] =
                "function \"" + g.functions[static_cast<std::size_t>(callee)].name + "\" runs inside \"" + g.functions[f].name + "\", which is read as a value, so it only computes";
            todo.push_back(callee);
          }
          continue;
        }
        // (what it sets of its own local variables is part of computing: they are gone with the call)
        const bool computes = d.type == "flow.reroute" || d.type == "func.return" || (d.kind == NodeKind::flow && !d.latent && (!d.memory || d.loop)) ||
                              !at(x).node->param("scope").empty();
        if (!computes)
          return fail(because[f] + ": " + title(x) + (d.latent ? " waits" : " changes something") + ". Call the function as a step instead (My Blueprint: untick Pure)", x);
      }
    }
    // In a circle: a function read as a value would read itself - a value has no circles (call it
    // as a step); and what its steps give stays on its own path (a member of the class would be
    // one for all its calls: Shape::locals).
    for (std::size_t f = 0; f < count; ++f) {
      if (circle[f] < 0) continue;
      const std::string through = [&] {
        for (const auto& [c, node] : calls[f])
          if (circle[static_cast<std::size_t>(c)] == circle[f] && c != static_cast<int>(f)) return " (through \"" + g.functions[static_cast<std::size_t>(c)].name + "\")";
        return std::string();
      }();
      if (value[f]) {
        int node = -1;
        for (int i : by_id)
          if (at(i).def->type == "func.pure" && at(i).node->param("function") == g.functions[f].name) node = i;
        return fail("function \"" + g.functions[f].name + "\" calls itself" + through + " and is read as a value: a value does not read itself - call it as a step (My Blueprint: untick Pure)", node);
      }
      for (int x : steps[f])
        if (at(x).member && (!at(x).def->memory || at(x).def->loop))
          return fail("function \"" + g.functions[f].name + "\" calls itself" + through + ", so every call has its own values: what " + title(x) +
                          " gives is read where it may not have run in this call, or outside the function's path after it",
                      x);
    }
    return places_ok(steps, calls);
  }

  /// A call that gives a function a place inside a list - Cars[i], Cars[i].Wheels[j] - holds that
  /// place while the function runs (in the Blueprint's C++ the function has a reference into the
  /// list). So nothing the function does, itself or through what it calls, changes how long
  /// that list is or puts another list where it stands: an entry that is held stays where it is.
  /// That keeps "no index leads beside a list" true in every tier.
  bool places_ok(const std::vector<std::vector<int>>& steps, const std::vector<std::vector<std::pair<int, int>>>& calls) {
    const std::size_t count = g.functions.size();
    struct Write {
      Graph::Root kind = Graph::Root::none;  // what `root` is where the write is seen from: a variable of the Blueprint, a reference input or a local variable of the function
      std::string root;
      std::vector<std::string> path;
      bool resizes = false;                  // a step that changes a list's length (else: a Set - what stands there is replaced)
      int node = -1;
    };
    std::vector<std::vector<Write>> writes(count);
    std::vector<int> raises(count, -1);      // a step of the function that may run handlers (NodeDef::raises): anything the Blueprint holds may change
    // (Reserve changes nothing one can read - but in the class the list moves: what a function holds of it would be gone)
    auto writes_place = [](const std::string& t) {
      return t == "var.set" || t == "var.take" || t == "list.add" || t == "list.insert" || t == "list.remove_at" || t == "list.remove" || t == "list.clear" || t == "list.resize" ||
             t == "list.append" || t == "list.insert_list" || t == "list.reserve" || t == "list.sort" || t == "list.copy_bytes" || t == "text.set_code" ||
             // (a map's or a set's steps put entries in or take them out - and move the others: a map's values are its entries)
             t == "map.set" || t == "map.add" || t == "map.remove" || t == "map.remove_at" || t == "map.clear" || t == "map.reserve" ||
             t == "set.add" || t == "set.remove" || t == "set.remove_at" || t == "set.clear" || t == "set.reserve";
    };
    // what a call's function does, as the caller sees it: a write through one of its reference
    // inputs is a write at the place the call gave that input
    auto through = [&](std::size_t callee, int call) {
      std::vector<Write> seen;
      for (const Write& w : writes[callee]) {
        if (w.kind == Graph::Root::variable) {
          seen.push_back(w);
          seen.back().node = call;
          continue;
        }
        if (w.kind != Graph::Root::reference) continue;  // (its own local variables are gone with it)
        const std::string prefix = ref_key(w.root, "");
        Variable named;
        Write mapped;
        mapped.kind = g.root_of(*at(call).node, named, prefix);
        mapped.root = at(call).node->param(prefix + "variable");
        if (!path_steps(at(call).node->param(prefix + "path"), mapped.path)) continue;
        mapped.path.insert(mapped.path.end(), w.path.begin(), w.path.end());
        mapped.resizes = w.resizes;
        mapped.node = call;
        seen.push_back(std::move(mapped));
      }
      return seen;
    };
    // (callees first - where functions call each other in a circle, the rounds below see to the rest)
    std::vector<u8> done(count, 0);
    std::vector<std::size_t> order;
    for (std::size_t start = 0; start < count; ++start) {
      std::vector<std::pair<std::size_t, std::size_t>> stack{{start, 0}};
      if (done[start]) continue;
      done[start] = 1;
      while (!stack.empty()) {
        const std::size_t f = stack.back().first;
        if (stack.back().second < calls[f].size()) {
          const std::size_t callee = static_cast<std::size_t>(calls[f][stack.back().second++].first);
          if (!done[callee]) {
            done[callee] = 1;
            stack.push_back({callee, 0});
          }
          continue;
        }
        order.push_back(f);
        stack.pop_back();
      }
    }
    // what each function does itself, then with what its calls do - again and again where
    // functions call each other in a circle, until nothing new comes (a path through a value's
    // fields and entries is as long as its type is deep: it ends)
    std::vector<std::vector<Write>> own(count);
    for (std::size_t f : order) {
      for (int x : steps[f]) {
        const std::string& t = at(x).def->type;
        if (at(x).def->raises && raises[f] < 0) raises[f] = x;
        if (!writes_place(t)) continue;
        Variable named;
        Write w;
        w.kind = g.root_of(*at(x).node, named);
        w.root = at(x).node->param("variable");
        if (w.kind == Graph::Root::none || !path_steps(at(x).node->param("path"), w.path)) continue;
        // (a Take puts the zero where something stood, like a Set; Sort puts other items there, Copy Bytes other bytes)
        w.resizes = t != "var.set" && t != "var.take" && t != "list.sort" && t != "list.copy_bytes" && t != "text.set_code";
        w.node = x;
        own[f].push_back(std::move(w));
      }
    }
    auto key = [](const Write& w) {
      std::string k = std::to_string(static_cast<int>(w.kind)) + (w.resizes ? "+" : "=") + w.root;
      for (const std::string& s : w.path) k += "\x1f" + s;
      return k;
    };
    for (bool changed = true; changed;) {
      changed = false;
      for (std::size_t f : order) {
        std::vector<Write> now = own[f];
        for (const auto& [callee, call] : calls[f]) {
          for (Write& w : through(static_cast<std::size_t>(callee), call)) now.push_back(std::move(w));
          if (raises[static_cast<std::size_t>(callee)] >= 0 && raises[f] < 0) {
            raises[f] = call;
            changed = true;
          }
        }
        std::set<std::string> seen;
        std::vector<Write> once;
        for (Write& w : now)
          if (seen.insert(key(w)).second) once.push_back(std::move(w));
        if (once.size() != writes[f].size()) changed = true;
        writes[f] = std::move(once);
      }
    }
    // every call - in a function, in an event -: the places it holds against what its function does
    for (int call : by_id) {
      if (at(call).def->type != "func.call" && at(call).def->type != "func.pure") continue;
      int callee = -1;
      for (std::size_t f = 0; f < count; ++f)
        if (g.functions[f].name == at(call).node->param("function")) callee = static_cast<int>(f);
      if (callee < 0) continue;
      {
        const Function& fn = g.functions[static_cast<std::size_t>(callee)];
        const std::vector<Write> during = through(static_cast<std::size_t>(callee), call);
        for (const FunctionPin& in : fn.inputs) {
          if (!in.ref) continue;
          const std::string prefix = ref_key(in.name, "");
          std::vector<std::string> held;
          Variable named;
          const Graph::Root kind = g.root_of(*at(call).node, named, prefix);
          const std::string root = at(call).node->param(prefix + "variable");
          if (!path_steps(at(call).node->param(prefix + "path"), held)) continue;
          if (std::find(held.begin(), held.end(), std::string()) == held.end()) continue;  // (no entry of a list on the way: nothing to hold)
          const std::string place = root + at(call).node->param(prefix + "path");
          (void)kind;
          // (an entry of a list of a fixed length stays where it is whatever runs: nothing changes how long that
          // list is - TypeRef::count. Only an entry of a list of any length, of a map, of an owned value can be gone
          // after a handler)
          std::vector<std::size_t> lists;  // (the entries on the way that are in such a list, by their place in the path)
          bool known = true;
          std::size_t entry = 0;
          TypeRef along{named.type, named.of, named.count};
          for (const std::string& step : held) {
            if (step.empty()) {
              if (!is_list(along.type) && along.type != PinType::map) { known = false; break; }
              if (along.type == PinType::map || along.count == 0) lists.push_back(entry);
              along = along.type == PinType::map ? value_type(along) : TypeRef{element_of(along.type), along.of};
              ++entry;
              continue;
            }
            const StructType* s = along.type == PinType::structure ? g.structure(along.of) : nullptr;
            const int k = s ? s->field(step) : -1;
            if (k < 0) { known = false; break; }
            along = s->fields[static_cast<std::size_t>(k)].type;
          }
          if (raises[static_cast<std::size_t>(callee)] >= 0 && (!known || (!lists.empty() && at(call).def->type != "func.call")))
            return fail(title(call) + " gives " + fn.name + " the place " + place + " - an entry of a list -, and " + fn.name + " may run handlers while it holds it (" +
                            title(raises[static_cast<std::size_t>(callee)]) + "): " + (known ? "a value read so cannot be checked - call it as a step" : "what the place goes through is not known") +
                            ". Give it the entry's index instead, or the value",
                        call);
          // A handler may change how long such a list is while the function holds the entry - in C++ the reference would
          // then go nowhere (undefined). The call is checked: the lists keep their length (and, in the class, where their
          // entries are), or the run stops there with an error (held / Runtime::held_lost - docs/blueprint_cpp.md).
          if (raises[static_cast<std::size_t>(callee)] >= 0 && !lists.empty()) held_calls[call].push_back({prefix, lists});
          for (const Write& w : during) {
            if (w.kind != kind || w.root != root || w.path.size() > held.size() || !std::equal(w.path.begin(), w.path.end(), held.begin())) continue;
            // (the write stands at or above the place that is held: does it reach a list the place goes through?)
            bool reaches = false;
            if (w.resizes) reaches = w.path.size() < held.size() && held[w.path.size()].empty();
            else reaches = std::find(held.begin() + static_cast<std::ptrdiff_t>(w.path.size()), held.end(), std::string()) != held.end();
            if (!reaches) continue;
            return fail(title(call) + " gives " + fn.name + " the place " + place + " - an entry of a list -, and while " + fn.name + " holds it, " +
                            (w.resizes ? "the length of " : "what stands at ") + root + path_text(w.path) + " is changed: an entry that is held stays where it is. " +
                            "Give the function the entry's index instead, or change the list after the call",
                        call);
          }
        }
      }
    }
    return true;
  }

  /// What the notation cannot write, and so no Blueprint may be.
  bool rules() {
    std::set<std::string> names, node_names;
    for (const auto& d : lib.all()) node_names.insert(node_name(d->type));
    auto name_ok = [&](const std::string& name, const std::string& what) {
      if (!cpp_name_ok(name))
        return fail(what + " \"" + name + "\" is no name C++ can write: letters, digits and _, not a word of C++ or of the notation (f32, loop, n1 ...)");
      if (node_names.count(name)) return fail(what + " \"" + name + "\" is the name of a node");
      return true;
    };
    // An enum is a type of the Blueprint's C++: its name and its values' names are C++ names, and
    // what is of its type holds one of its values.
    for (const EnumType& e : g.enums) {
      if (!name_ok(e.name, "the enum")) return false;
      if (!names.insert(e.name).second) return fail("the name \"" + e.name + "\" is used twice");
      if (e.name.size() > 5 && e.name.substr(e.name.size() - 5) == "_list") return fail("the enum \"" + e.name + "\": a name that ends in _list reads as a list");
      if (e.values.empty()) return fail("the enum " + e.name + " has no values");
      std::set<std::string> seen;
      for (const std::string& v : e.values) {
        if (!cpp_name_ok(v)) return fail("the value \"" + v + "\" of " + e.name + " is no name C++ can write: letters, digits and _, not a word of C++ or of the notation");
        if (!seen.insert(v).second) return fail("the enum " + e.name + " has two values called \"" + v + "\"");
      }
    }
    auto typed_ok = [&](const std::string& what, PinType type, const std::string& of, const json::Value& value) {
      if (element_of(type) == PinType::structure) {
        if (!g.structure(of)) return fail(what + " is of the struct \"" + of + "\", which is not declared");
        if (!is_value_of(Value::from_json(value, type, g, of), {type, of}, g)) return fail(what + " holds what is no value of " + of);
        return true;
      }
      if (element_of(type) == PinType::actor) {   // (an actor comes from its world: one written down is none)
        const auto zero = [](const json::Value& j) { return j.is_null() || (j.is_number() && j.as_number() == 0); };
        bool none = zero(value) || value.is_array();
        if (value.is_array())
          for (std::size_t k = 0; k < value.size(); ++k) none = none && zero(value[k]);
        if (!none) return fail(what + " holds an actor as a number: an actor comes from its world (Self, Find Actor, Spawn Actor, an event) - one written down is none (Actor{})");
        return true;
      }
      if (element_of(type) != PinType::enumeration) return true;
      const EnumType* e = g.enumeration(of);
      if (!e) return fail(what + " is of the enum \"" + of + "\", which is not declared");
      const Value v = Value::from_json(value, type);
      for (std::size_t k = 0, count = type == PinType::enumeration ? 1 : v.size(); k < count; ++k)
        if (!enums::is_value(e->values.size(), type == PinType::enumeration ? v.i : v.item(k).i)) return fail(what + " holds what is no value of " + e->name);
      return true;
    };
    // A struct is a type of the Blueprint's C++ too: its name and its fields' names are C++ names,
    // and a field is of a type declared above the struct - no struct contains itself.
    for (std::size_t at = 0; at < g.structs.size(); ++at) {
      const StructType& st = g.structs[at];
      if (!name_ok(st.name, "the struct")) return false;
      if (!names.insert(st.name).second) return fail("the name \"" + st.name + "\" is used twice");
      if (st.name.size() > 5 && st.name.substr(st.name.size() - 5) == "_list") return fail("the struct \"" + st.name + "\": a name that ends in _list reads as a list");
      if (st.fields.empty()) return fail("the struct " + st.name + " has no fields");
      if (st.fields.size() > StructType::kMaxFields) return fail("the struct " + st.name + " has " + std::to_string(st.fields.size()) + " fields: " + std::to_string(StructType::kMaxFields) + " at most");
      std::set<std::string> seen;
      for (const StructField& f : st.fields) {
        if (!cpp_name_ok(f.name)) return fail("the field \"" + f.name + "\" of " + st.name + " is no name C++ can write: letters, digits and _, not a word of C++ or of the notation");
        if (!seen.insert(f.name).second) return fail("the struct " + st.name + " has two fields called \"" + f.name + "\"");
        if (g.enumeration(f.name) || g.structure(f.name)) return fail("the field \"" + f.name + "\" of " + st.name + " has the name of a type of this Blueprint");
        if (f.type.type == PinType::exec || f.type.type >= PinType::count) return fail("the field " + f.name + " of " + st.name + " has no type");
        if (element_of(f.type.type) == PinType::structure) {
          std::size_t inner = 0;
          while (inner < g.structs.size() && g.structs[inner].name != f.type.of) ++inner;
          if (inner == at) return fail("the struct " + st.name + " contains itself (the field " + f.name + ")");
          if (inner >= at) return fail("the field " + f.name + " of " + st.name + " is of the struct \"" + f.type.of + "\", which is not declared above it");
        }
        if (!typed_ok("the field " + f.name + " of " + st.name, f.type.type, f.type.of, f.value)) return false;
      }
    }
    for (const Variable& v : g.variables) {
      if (!v.from.empty()) {
        // (a constant of a library, in the one graph a Blueprint is with it: "Library::Name", both names of C++)
        if (!v.constant || v.name.rfind(v.from + "::", 0) != 0 || !name_ok(v.name.substr(v.from.size() + 2), "the constant")) return fail("\"" + v.name + "\" is no constant of the library " + v.from);
        if (!names.insert(v.name).second) return fail("the constant " + v.name + " is held twice");
        if (!typed_ok("the constant " + v.name, v.type, v.of, v.value)) return false;
        continue;
      }
      if (!name_ok(v.name, "the variable")) return false;
      if (!names.insert(v.name).second) return fail("the name \"" + v.name + "\" is used twice");
      if (!typed_ok("the variable " + v.name, v.type, v.of, v.value)) return false;
    }
    // A library's name is the name of a base class in the Blueprint's C++. A variable, a function
    // or an input may have that name too - where the library is meant it is written Library::name,
    // and C++ looks only for a type there. A type of the Blueprint with that name would be found.
    for (const std::string& used : g.uses) {
      if (!name_ok(used, "the library")) return false;
      if (g.enumeration(used) || g.structure(used)) return fail("the library \"" + used + "\" has the name of a type the Blueprint has: where " + used + "::function is written, C++ would find the type");
    }
    for (const Function& f : g.functions) {
      if (!f.from.empty()) {
        // (a function of a library: "Library::function", both names of C++)
        if (f.name.rfind(f.from + "::", 0) != 0 || !name_ok(f.name.substr(f.from.size() + 2), "the function")) return fail("\"" + f.name + "\" is no function of the library " + f.from);
        if (!names.insert(f.name).second) return fail("the function " + f.name + " is held twice");
        continue;
      }
      if (!name_ok(f.name, "the function")) return false;
      if (!names.insert(f.name).second) return fail("the name \"" + f.name + "\" is used twice (a variable and a function, or two functions)");
    }
    for (const Function& f : g.functions) {
      if (names.count(f.name + "Result")) return fail("\"" + f.name + "Result\" is taken by the function " + f.name + " (the type of its results in C++)");
      for (const auto* pins : {&f.inputs, &f.outputs}) {
        std::set<std::string> seen;
        for (const FunctionPin& p : *pins) {
          if (!name_ok(p.name, "the pin")) return false;
          if (!seen.insert(p.name).second) return fail("function \"" + f.name + "\" has two pins called \"" + p.name + "\"");
          // (a function of a library is a function of the library's class in C++: its inputs and local
          // variables hide nothing of this Blueprint - the library has no variables, and its names are its own)
          if (pins == &f.inputs && f.from.empty() && names.count(p.name)) return fail("the input \"" + p.name + "\" of " + f.name + " has the name of a variable or a function");
          if (!typed_ok("\"" + p.name + "\" of " + f.name, p.type, p.of, p.value)) return false;
        }
      }
      // A local variable is a local of the function's C++: it hides nothing - no variable, no
      // function, no type, none of the function's pins.
      std::set<std::string> locals;
      for (const FunctionPin& l : f.locals) {
        if (!name_ok(l.name, "the local variable")) return false;
        if (!locals.insert(l.name).second) return fail("function \"" + f.name + "\" has two local variables called \"" + l.name + "\"");
        if (f.from.empty() && names.count(l.name)) return fail("the local variable \"" + l.name + "\" of " + f.name + " has the name of a variable, a function or a type");
        if (f.input(l.name) || f.output(l.name)) return fail("the local variable \"" + l.name + "\" of " + f.name + " has the name of one of its pins");
        if (l.type == PinType::exec || l.type >= PinType::count) return fail("the local variable " + l.name + " of " + f.name + " has no type");
        if (!typed_ok("the local variable " + l.name + " of " + f.name, l.type, l.of, l.value)) return false;
      }
      int entries = 0;
      for (const Info& x : n) entries += x.def->type == "func.entry" && x.node->param("function") == f.name ? 1 : 0;
      if (f.external) {
        // A function of another Blueprint: a declaration - no body, no local variables, called as a step.
        for (int i : by_id) {
          const std::string& t = at(i).def->type;
          if ((t == "func.entry" || t == "func.return" || t == "func.call" || t == "func.pure") && at(i).node->param("function") == f.name)
            return fail("\"" + f.name + "\" is a function of another Blueprint: it has no body here and is called with Call on Actor (" + title(i) + ")", i);
        }
        if (f.pure) return fail("function \"" + f.name + "\" is a function of another Blueprint: what it does is not known here, so it is called as a step (not Pure)");
        if (!f.locals.empty()) return fail("function \"" + f.name + "\" is a function of another Blueprint: it has no local variables here");
        continue;
      }
      if (!f.from.empty() && entries == 0) {
        // A function of a library the Blueprint uses: what it looks like - its body is the
        // library's. (In the one graph a Blueprint is with its libraries, the body is there.)
        if (!g.uses_library(f.from)) return fail(f.name + " is a function of the library " + f.from + ", which the Blueprint does not use");
        for (int i : by_id) {
          const std::string& t = at(i).def->type;
          if ((t == "func.return" || t == "func.call_on") && at(i).node->param("function") == f.name)
            return fail(f.name + " is a function of the library " + f.from + ": its body is there, and it is called directly (" + title(i) + ")", i);
        }
        continue;
      }
      if (entries != 1) return fail("function \"" + f.name + "\" needs exactly one Function Entry node (it has " + std::to_string(entries) + ")");
    }
    for (int i : by_id) {
      const Info& x = at(i);
      const std::string& t = x.def->type;
      if (t == "func.entry" || t == "func.return" || t == "func.call" || t == "func.pure" || t == "func.call_on" || t == "func.callback")
        if (!function_of(i)) return fail(title(i) + " names a function that is not there", i);
      bool names_variable = false;
      for (const ParamDef& pd : x.def->params) names_variable = names_variable || pd.kind == ParamDef::Kind::variable;
      if (names_variable) {
        Variable named;
        const Graph::Root root = g.root_of(*x.node, named);
        if (root == Graph::Root::none) return fail(title(i) + " names a variable that is not there", i);
        // A local variable is there while its function's call runs: on a path of that function,
        // in that function's own body. So is an input of the function that is named like one.
        if (const std::string scope = x.node->param("scope"); !scope.empty()) {
          const std::string what = root == Graph::Root::local ? "local variable" : "input";
          const int where = place_of(i);
          const int owner = where >= 0 && ctx[static_cast<std::size_t>(where)].first == kCallable && !(x.own && !x.pure) ? ctx[static_cast<std::size_t>(where)].second : -1;
          if (where == detached)
            return fail(title(i) + " reads the " + what + " \"" + named.name + "\" of " + scope + ", and nothing reads it: wire it on a path of that function, or remove it", i);
          if (owner < 0 || at(owner).def->type != "func.entry" || at(owner).node->param("function") != scope)
            return fail(title(i) + " uses the " + what + " \"" + named.name + "\" of " + scope + " outside a path of that function: a local variable is there while the function's call "
                            "runs - not after a wait (Delay), not in an event or another function, and paths that meet before it must all come from one Branch or Switch",
                        i);
        }
      } else if (const std::string scope = x.node->param("scope"); !scope.empty() && (t == "func.call" || t == "func.pure" || t == "func.callback")) {
        // A call that names places of a function - its local variables, its inputs - stands on a
        // path of that function, like a node of one of its local variables.
        const int where = place_of(i);
        const int owner = where >= 0 && ctx[static_cast<std::size_t>(where)].first == kCallable && !(x.own && !x.pure) ? ctx[static_cast<std::size_t>(where)].second : -1;
        if (where != detached && (owner < 0 || at(owner).def->type != "func.entry" || at(owner).node->param("function") != scope))
          return fail(title(i) + " names places of " + scope + " outside a path of that function: its local variables and inputs are there while the function's call runs", i);
      }
      if (x.def->problem)
        if (const std::string why = x.def->problem(*x.node, g); !why.empty()) return fail(title(i) + ": " + why, i);
      for (const ParamDef& pd : x.def->params) {
        if (pd.kind != ParamDef::Kind::type) continue;
        const std::string value = x.node->param(pd.key, pd.def);
        bool known = false;
        for (const TypeRef& choice : type_choices(pd, g)) known = known || value == type_text(choice);
        if (!known) return fail(title(i) + ": \"" + value + "\" is no " + (pd.enums_only ? "enum of this Blueprint" : pd.structs_only ? "struct of this Blueprint" : "type it can have"), i);
      }
      for (int k : x.data_in) {
        // (an enum's value typed into a pin is one of its values)
        const PinDef& pin = x.in[static_cast<std::size_t>(k)];
        const json::Value* typed = x.node->value(pin.id);
        if (typed && !typed_ok(title(i) + ": \"" + pin.id + "\"", pin.type, pin.of, *typed)) return false;
      }
      if (t == "math.formula") {
        const std::string text = x.node->param("formula", "a + b"), types = x.node->param("types", "f32 f32");
        const Formula& f = Formula::cached(text, types);
        for (const std::string& input : f.inputs())
          if (!cpp_name_ok(input)) return fail(title(i) + ": \"" + input + "\" cannot be an input's name (a word of C++ or of the notation)", i);
      }
      if (x.event && t != "func.entry")
        for (int k : x.data_out)
          if (names.count(x.out[static_cast<std::size_t>(k)].id))
            return fail("\"" + x.out[static_cast<std::size_t>(k)].id + "\" is an output of " + title(i) + ": a variable or function cannot have that name", i);
      if (x.form == Form::give) {
        // on a path of its own function: in that function's own body
        const bool in_body = !x.own && x.place >= 0 && ctx[static_cast<std::size_t>(x.place)].first == kCallable;
        const int owner = in_body ? ctx[static_cast<std::size_t>(x.place)].second : -1;
        if (owner < 0 || at(owner).def->type != "func.entry" || at(owner).node->param("function") != x.node->param("function"))
          return fail("Return (node " + std::to_string(x.node->id) +
                          ") is not on a path of its own function: not after a wait (Delay), not in an event, and paths that meet before it must all come from one "
                          "Branch or Switch",
                      i);
      }
      for (int k : x.data_out) {
        const std::string& id = x.out[static_cast<std::size_t>(k)].id;
        PinType type;
        if (id.empty() || !is_start(id[0]) || cpp_keyword(id) || type_of_cpp(id, type) || old_number_name(id) || !std::all_of(id.begin(), id.end(), is_part))
          return fail(title(i) + ": the output \"" + id + "\" has no name C++ can write", i);
      }
    }
    return paths_ok() && functions_ok();
  }
};

// ---------------------------------------------------------------------------
// writing

struct Writer {
  Shape& s;
  std::string out;
  std::vector<int> order;  // the nodes in the order the text names them
  /// The const references of a function (FunctionPin::ref of a local variable) declared where the text stands: from their
  /// `const Type& name = value;` to the end of its braces. One read anywhere else is no C++: `ref_error` says where.
  std::vector<std::string> refs_open;
  std::string ref_error;
  u32 ref_error_node = 0;
  /// The const reference a node's place is rooted in (its local variable) - null: none.
  const FunctionPin* const_ref_of(int x, const std::string& prefix = {}) {
    const Node& n = *at(x).node;
    if (!n.param(prefix + "bound").empty() || (!prefix.empty() && n.param(prefix + "variable").empty())) return nullptr;
    const Function* f = n.param("scope").empty() ? nullptr : s.g.function(n.param("scope"));
    const FunctionPin* l = f ? f->local(n.param(prefix + "variable")) : nullptr;
    return l && l->ref ? l : nullptr;
  }
  /// A const reference read here: it must be named here (refs_open) - the first place it is not is the error.
  void read_ref(int x, const FunctionPin& l) {
    if (!ref_error.empty() || std::find(refs_open.begin(), refs_open.end(), l.name) != refs_open.end()) return;
    ref_error = l.name + " is a const reference: it is read from where it is declared (" + l.name + " = value) to the end of its braces - not here (" +
                s.lib.title(*at(x).node) + ")";
    ref_error_node = at(x).node->id;
  }

  explicit Writer(Shape& shape) : s(shape) {}

  Info& at(int i) { return s.at(i); }
  static std::string pad(int ind) { return std::string(static_cast<std::size_t>(ind) * 2, ' '); }
  void line(int ind, const std::string& text) { out += pad(ind) + text + "\n"; }
  std::string id(int x) { return std::to_string(at(x).node->id); }

  /// The name of a node's function with its settings: flow_tween<"smooth">.
  std::string callee(int x) { return node_name(at(x).def->type) + settings_of(*at(x).def, *at(x).node, s.g, cls_); }
  std::string cls_;  // the name of the Blueprint's class in the text (write)

  std::string literal_of(int x, int k) {
    const Info& X = at(x);
    const PinDef& p = X.in[static_cast<std::size_t>(k)];
    const json::Value* typed = X.node->value(p.id);
    // (a value for a list of a fixed length is written with its type - Fixed<Float, 3>{...}, as for a place)
    return literal(Value::from_json(typed ? *typed : p.def, p.type, s.g, p.of), TypeRef{p.type, p.of, p.count}, s.g);
  }

  /// What input `k` of `x` is given, as an expression standing in the body `c`.
  std::string value(int x, int k, int c, bool convert = true) {
    const auto [from, o] = at(x).src[static_cast<std::size_t>(k)];
    if (from < 0) return literal_of(x, k);
    const PinDef pin = at(from).out[static_cast<std::size_t>(o)];
    std::string e;
    if (at(from).pure) {
      // (a function's value and a Break name what is read, whatever they give: Calc(x).r, struct_break<Weapon>(Held).Damage)
      const std::string& kind = at(from).def->type;
      const std::string suffix = kind == "func.pure" || kind == "struct.break" || at(from).data_out.size() > 1 ? "." + pin.id : std::string();
      e = (at(from).named ? "n" + id(from) + "()" : pure(from, c)) + suffix;
    } else if (at(from).event && at(from).place == c) {
      e = pin.id;  // an event's or a function's own value, inside its own body: the parameter
    } else {
      e = "n" + id(from) + "." + pin.id;
    }
    // (no wire converts: a wire joins pins of one type - or a list of whole numbers an input of any of them takes, kAnyWidth)
    (void)convert;
    return e;
  }
  /// The place a node names, as C++ writes it: its variable and from there its path - a field
  /// by its name, a list entry by the value of its index input: Cars[n4.index].Wheels[0].
  /// `prefix`: "" for the node's own place; "<input>." for the place a call gives that reference
  /// input of its function (logic::ref_key).
  /// `read`: the place is read (Get) - where its path has an entry of a list and its variable can be changed, the
  /// variable is read as it stands: kern::read(Cars)[i].Speed (a const view: an entry beyond the list is the zero of
  /// its type, read there - nothing is made beside the list, nothing is called).
  std::string place_text(int x, int c, const std::string& prefix = {}, bool read = false) {
    std::string r = at(x).node->param(prefix + "variable");
    const FunctionPin* ref = const_ref_of(x, prefix);
    if (ref) read_ref(x, *ref);
    if (read && !ref && prefix.empty() && at(x).node->param("bound").empty() && at(x).node->param("path").find("[]") != std::string::npos) {
      Variable named;
      const Graph::Root root = s.g.root_of(*at(x).node, named);
      if (root == Graph::Root::variable || root == Graph::Root::local || root == Graph::Root::reference || root == Graph::Root::input) r = "kern::read(" + r + ")";
    }
    if (prefix.empty() && !at(x).node->param("bound").empty()) {
      // (a place of the engine: the output of the node that bound it - n12.result)
      const EngineFunction* f = bound_function(s.g, *at(x).node);
      r = "n" + at(x).node->param("bound") + "." + (f ? f->outputs[0].id : "result");
    }
    std::vector<std::string> steps;
    if ((prefix.empty() && !names_place(*at(x).def)) || !path_steps(at(x).node->param(prefix + "path"), steps)) return r;
    std::size_t entry = 0;
    for (const std::string& step : steps) {
      if (!step.empty()) {
        r += "." + step;
        continue;
      }
      int pin = -1;
      const std::vector<int> pins = at(x).data_in;
      for (int k : pins)
        if (at(x).in[static_cast<std::size_t>(k)].id == prefix + path_pin(entry)) pin = k;
      const std::string index = pin >= 0 ? value(x, pin, c) : std::string("0");
      r += "[" + index + "]";
      ++entry;
    }
    return r;
  }
  /// The lists a call holds an entry of (Shape::held_calls), outermost first: each as the place it is, up to the
  /// entry - "Cars, Cars[n4.index].Wheels" (none: "").
  std::string held_lists(int x, int c) {
    auto it = s.held_calls.find(x);
    if (it == s.held_calls.end()) return {};
    std::string r;
    const std::size_t named = order.size();   // (the call names its nodes where it stands: the lists name them again)
    for (const auto& [prefix, lists] : it->second) {
      std::string place = at(x).node->param(prefix + "variable");
      std::vector<std::string> steps;
      if (!path_steps(at(x).node->param(prefix + "path"), steps)) continue;
      std::size_t entry = 0;
      for (const std::string& step : steps) {
        if (!step.empty()) {
          place += "." + step;
          continue;
        }
        if (std::find(lists.begin(), lists.end(), entry) != lists.end()) r += (r.empty() ? "" : ", ") + place;
        int pin = -1;
        for (int k : at(x).data_in)
          if (at(x).in[static_cast<std::size_t>(k)].id == prefix + path_pin(entry)) pin = k;
        place += "[" + (pin >= 0 ? value(x, pin, c) : std::string("0")) + "]";
        ++entry;
      }
    }
    order.resize(named);
    return r;
  }
  /// What a call gives its function's inputs, in their order: a value for an input by value,
  /// the place for a reference - Car_step(Cars[n4.index], 0.5).
  /// Does a value of this type hold memory of its own - a text, a list, a struct with one of
  /// them? (Handing such a value over instead of copying it is what std::move says.)
  bool holds_memory(PinType type, const std::string& of, int depth = 0) const {
    if (type == PinType::text || is_list(type)) return true;
    if (type != PinType::structure || depth > 16) return false;
    const StructType* st = s.g.structure(of);
    if (!st) return false;
    for (const StructField& f : st->fields)
      if (holds_memory(f.type.type, f.type.of, depth + 1)) return true;
    return false;
  }

  /// What the step right before `x` gave, read by the input `k` of `x` alone. "Right before": a
  /// plain step whose one path leads to `x`, and no other path does - `x` runs once after each
  /// of its runs and never without one.
  bool from_step_before(int x, int k) {
    const std::pair<int, int> read = at(x).src[static_cast<std::size_t>(k)];
    if (read.first < 0 || at(read.first).form != Form::plain || at(x).entered != 1) return false;
    const Info& F = at(read.first);
    const PinDef pin = F.out[static_cast<std::size_t>(read.second)];
    if (!holds_memory(pin.type, pin.of) || pin.type != at(x).in[static_cast<std::size_t>(k)].type) return false;
    if (F.dst.size() != 1 || F.dst[0].first != x) return false;
    int reads = 0;
    for (const auto& [reader, input] : F.readers) reads += at(reader).src[static_cast<std::size_t>(input)] == read ? 1 : 0;
    return reads == 1;
  }
  // ---- what is needed again: the local variables and the inputs by value of a function ----
  // A call of a function has them for itself (in the class they are C++'s own local variables).
  // So whether one is needed again is a question about the steps of that call alone: is it read
  // on a way from here before it is set anew?
  struct CallFlow {
    std::vector<int> steps;                                  // the steps a call of the function may run
    std::map<int, std::vector<std::string>> reads;           // per step: the names it reads - in its values, at its place
    std::map<int, std::string> sets;                         // per step: the local variable it sets as a whole
    std::map<std::string, std::vector<u8>> needed;           // per name, per node: read after that step, before it is set anew
  };
  std::vector<std::vector<int>> next_;  // per node: the steps that may run after it
  std::map<int, CallFlow> flows_;       // per Function Entry

  static bool names_variable(const std::string& key) { return key == "variable" || (key.size() > 9 && key.compare(key.size() - 9, 9, ".variable") == 0); }
  /// The steps reached from `from` along the exec wires.
  std::vector<int> reached(int from) {
    std::vector<int> seen;
    if (from >= 0) seen.push_back(from);
    for (std::size_t next = 0; next < seen.size(); ++next)
      for (const auto& d : at(seen[next]).dst)
        if (d.first >= 0 && std::find(seen.begin(), seen.end(), d.first) == seen.end()) seen.push_back(d.first);
    return seen;
  }
  /// Can the path end at this step? A plain step and a Branch go on where every exec output is
  /// wired; a Return ends the call, not the path. Anything else may end it: an output nothing is
  /// wired to, a step that decides whether it goes on (Do Once, a Switch without that case), a
  /// loop that has completed, the last block of a Sequence, a wait.
  bool may_end(int y) {
    const Info& Y = at(y);
    if (Y.form == Form::give) return false;
    if ((Y.form != Form::plain && Y.form != Form::branch) || Y.dst.empty()) return true;
    for (const auto& d : Y.dst)
      if (d.first < 0) return true;
    return false;
  }
  /// What may run after a step: where its exec outputs lead - and, where the path ends inside the
  /// body of a loop, the loop again; inside a block of a Sequence, the blocks after it.
  void flow() {
    if (!next_.empty()) return;
    next_.assign(s.n.size(), {});
    for (std::size_t i = 0; i < s.n.size(); ++i)
      for (const auto& d : s.n[i].dst)
        if (d.first >= 0) next_[i].push_back(d.first);
    for (std::size_t i = 0; i < s.n.size(); ++i) {
      const Info& C = s.n[i];
      const bool loop = C.form == Form::loop || C.form == Form::loop_while;
      if (!loop && C.form != Form::sequence) continue;
      for (std::size_t k = 0; k < C.dst.size() && (!loop || k == 0); ++k)  // (a loop's body is its first output)
        for (int y : reached(C.dst[k].first)) {
          if (!may_end(y)) continue;
          if (loop) next_[static_cast<std::size_t>(y)].push_back(static_cast<int>(i));
          else
            for (std::size_t later = k + 1; later < C.dst.size(); ++later)
              if (C.dst[later].first >= 0) next_[static_cast<std::size_t>(y)].push_back(C.dst[later].first);
        }
    }
  }
  CallFlow& flow_of(int entry) {
    auto found = flows_.find(entry);
    if (found != flows_.end()) return found->second;
    flow();
    CallFlow& f = flows_[entry];
    f.steps.push_back(entry);
    for (std::size_t next = 0; next < f.steps.size(); ++next)
      for (int to : next_[static_cast<std::size_t>(f.steps[next])])
        if (std::find(f.steps.begin(), f.steps.end(), to) == f.steps.end()) f.steps.push_back(to);
    for (int y : f.steps) {
      const Info& Y = at(y);
      std::vector<std::string>& reads = f.reads[y];
      // (its values: what it reads through values, and the function's inputs it reads from the entry)
      std::vector<int> seen{y};
      for (std::size_t next = 0; next < seen.size(); ++next) {
        const Info& Q = at(seen[next]);
        for (const auto& from : Q.src) {
          if (from.first == entry) reads.push_back(at(entry).out[static_cast<std::size_t>(from.second)].id);
          if (from.first >= 0 && at(from.first).pure && std::find(seen.begin(), seen.end(), from.first) == seen.end()) seen.push_back(from.first);
        }
        if (seen[next] == y) continue;
        for (const auto& [key, named] : Q.node->params)
          if (names_variable(key)) reads.push_back(named);
      }
      // (its place: a Set of a whole local variable sets it - anything else at a place reads what is there)
      Variable named;
      const bool sets = Y.def->type == "var.set" && Y.node->param("path").empty() && s.g.root_of(*Y.node, named) == Graph::Root::local;
      if (sets) f.sets[y] = Y.node->param("variable");
      for (const auto& [key, value] : Y.node->params)
        if (names_variable(key) && !(sets && key == "variable")) reads.push_back(value);
    }
    return f;
  }
  /// Per node: is `name` - a local variable or an input by value of the function at `entry` -
  /// read after that step, before it is set anew?
  const std::vector<u8>& needed_after(int entry, const std::string& name) {
    CallFlow& f = flow_of(entry);
    auto found = f.needed.find(name);
    if (found != f.needed.end()) return found->second;
    std::vector<u8> before(s.n.size(), 0);
    std::vector<u8>& after = f.needed[name];
    after.assign(s.n.size(), 0);
    for (bool changed = true; changed;) {
      changed = false;
      for (int y : f.steps) {
        const std::size_t at_y = static_cast<std::size_t>(y);
        u8 out = 0;
        for (int to : next_[at_y]) out |= before[static_cast<std::size_t>(to)];
        const std::vector<std::string>& reads = f.reads[y];
        const auto set = f.sets.find(y);
        const u8 in = std::find(reads.begin(), reads.end(), name) != reads.end() || (out && !(set != f.sets.end() && set->second == name)) ? 1 : 0;
        if (out != after[at_y] || in != before[at_y]) changed = true;
        after[at_y] = out;
        before[at_y] = in;
      }
    }
    return after;
  }
  /// Does the input `k` of the step `x` read a local variable of its function, or one of its
  /// inputs by value, as a whole and for the last time - nothing else `x` reads names it, and
  /// nothing that may run after `x` reads it before it is set anew?
  bool last_use(int x, int k) {
    const std::pair<int, int> read = at(x).src[static_cast<std::size_t>(k)];
    if (read.first < 0 || at(x).place < 0) return false;
    const Info& F = at(read.first);
    const PinDef pin = F.out[static_cast<std::size_t>(read.second)];
    if (!holds_memory(pin.type, pin.of) || pin.type != at(x).in[static_cast<std::size_t>(k)].type) return false;
    std::string name;
    int entry = -1;
    if (F.def->type == "var.get") {
      Variable named;
      if (F.named || !F.node->param("path").empty() || s.g.root_of(*F.node, named) != Graph::Root::local) return false;
      name = F.node->param("variable");
      // (the function whose call has it: `x` stands in that function's own body - Shape::rules)
      if (s.ctx[static_cast<std::size_t>(at(x).place)].first == kCallable) entry = s.ctx[static_cast<std::size_t>(at(x).place)].second;
      if (entry < 0 || at(entry).def->type != "func.entry" || at(entry).node->param("function") != F.node->param("scope")) return false;
    } else if (F.def->type == "func.entry" && F.place == at(x).place) {
      const Function* f = s.g.function(F.node->param("function"));
      const FunctionPin* input = nullptr;
      if (f)
        for (const FunctionPin& in : f->inputs)
          if (in.name == pin.id) input = &in;
      if (!input || input->ref) return false;
      name = pin.id;
      entry = read.first;
    } else {
      return false;
    }
    // what `x` itself reads: its own inputs and, through them, the values they are made of - and its place
    std::vector<int> seen{x};
    for (std::size_t next = 0; next < seen.size(); ++next)
      for (const auto& from : at(seen[next]).src)
        if (from.first >= 0 && at(from.first).pure && std::find(seen.begin(), seen.end(), from.first) == seen.end()) seen.push_back(from.first);
    int reads = 0;
    for (int q : seen) {
      for (const auto& from : at(q).src) reads += from == read ? 1 : 0;
      if (q == read.first) continue;
      for (const auto& [key, named] : at(q).node->params)
        if (named == name && names_variable(key)) return false;
    }
    return reads == 1 && !needed_after(entry, name)[static_cast<std::size_t>(x)];
  }
  /// Does the value `x` (a node that takes its first input over: NodeDef::takes_first) take over
  /// the variable its first input reads? Where the one step that reads `x` sets that same
  /// variable, as a whole, to what `x` gives - `O = text_append(std::move(O), x, "")`: nothing
  /// reads the old value after `x` has it (the step sets it anew at once; what `x`'s other inputs
  /// read is read before - and an input that is O itself is O as it was, text_append sees to it).
  bool taken_first(int x, int k) {
    const Info& X = at(x);
    if (!X.def->takes_first || X.named || X.data_in.empty() || X.data_in[0] != k) return false;
    const int got = X.src[static_cast<std::size_t>(k)].first;
    if (got < 0 || at(got).named || at(got).def->type != "var.get" || !at(got).node->param("path").empty()) return false;
    int reader = -1, readers = 0, got_readers = 0;
    for (int i = 0; i < static_cast<int>(s.n.size()); ++i)
      for (const auto& from : at(i).src) {
        if (from.first == x) reader = i, ++readers;
        if (from.first == got) ++got_readers;
      }
    if (readers != 1 || got_readers != 1) return false;
    const Info& Y = at(reader);
    return !Y.pure && Y.def->type == "var.set" && Y.node->param("path").empty() && Y.node->param("variable") == at(got).node->param("variable") &&
           Y.node->param("scope") == at(got).node->param("scope");
  }
  /// Is what the input `k` of the step `x` reads needed by nothing once `x` has it? Then the text
  /// hands it over - std::move(Points), as C++ writes it (the graph has nothing to say for it:
  /// the wire is the same wire):
  /// - a local variable of the function or one of its inputs by value, read here for the last
  ///   time: in a Return always (the call is over - C++ does the same for a plain `return
  ///   Points;`), in any other step when no way from it reads the variable before it is set anew
  /// - what the step right before gave, read by this input alone
  /// A While reads its condition before every round, a value whenever it is read: they hand
  /// nothing over.
  bool hands_over(int x, int k) {
    const Info& X = at(x);
    if (X.pure) return taken_first(x, k);
    if (X.event || X.form == Form::loop_while) return false;
    return last_use(x, k) || from_step_before(x, k);
  }
  /// What input `k` of the step `x` is given: its value, handed over where `hands_over` says so.
  std::string given(int x, int k, int c) {
    const std::string e = value(x, k, c);
    return hands_over(x, k) ? "std::move(" + e + ")" : e;
  }

  std::string call_args(int x, int c) {
    const Function* f = s.g.function(at(x).node->param("function"));
    if (!f) return inputs(x, c);
    std::string r;
    for (const FunctionPin& in : f->inputs) {
      std::string a;
      if (in.ref) {
        a = place_text(x, c, ref_key(in.name, ""));
      } else {
        int pin = -1;
        const std::vector<int> pins = at(x).data_in;
        for (int k : pins)
          if (at(x).in[static_cast<std::size_t>(k)].id == in.name) pin = k;
        if (pin >= 0) a = given(x, pin, c);
      }
      r += (r.empty() ? "" : ", ") + a;
    }
    return r;
  }
  /// Is input `k` of `x` the index of a list entry in the node's path (written in its place)?
  bool in_place(int x, int k) { return names_place(*at(x).def) && is_path_pin(at(x).in[static_cast<std::size_t>(k)].id); }

  std::string inputs(int x, int c, const std::vector<std::string>& first = {}) {
    std::string r;
    for (const std::string& a : first) r += (r.empty() ? "" : ", ") + a;
    const std::vector<int> pins = at(x).data_in;
    for (int k : pins) {
      if (in_place(x, k)) continue;
      const std::string v = given(x, k, c);
      r += (r.empty() ? "" : ", ") + v;
    }
    return r;
  }

  /// The expression a value node is.
  std::string pure(int x, int c) {
    order.push_back(x);
    const std::string t = at(x).def->type;
    if (t == "var.get") return place_text(x, c, {}, true);
    if (t == "func.pure") {
      const std::string args = call_args(x, c);
      return at(x).node->param("function") + "(" + args + ")";
    }
    if (t == "func.callback") {
      // callback<&Terrain_lib::height_at>(self): the function, by its class, and the place its first input binds
      const std::string fn = at(x).node->param("function");
      const Function* f = s.g.function(fn);
      const std::string place = f && !f->inputs.empty() && f->inputs[0].ref ? place_text(x, c, ref_key(f->inputs[0].name, "")) : std::string();
      return "callback<&" + (fn.find("::") != std::string::npos ? fn : cls_ + "::" + fn) + ">(" + place + ")";
    }
    if (t == "math.formula") {
      // kern::formula<u32, f32>([](auto a, auto s) { return ...; }, values): the types of the inputs, the formula as it is
      const std::string text = at(x).node->param("formula", "a + b"), types_of = at(x).node->param("types", "f32 f32");
      const Formula& f = Formula::cached(text, types_of);
      std::string types, lambda = "[](";
      for (std::size_t i = 0; i < f.inputs().size(); ++i) {
        types += std::string(i ? ", " : "") + std::string(num::kind_name(i < f.types().size() ? f.types()[i] : num::Kind::f32));
        lambda += std::string(i ? ", " : "") + "auto " + f.inputs()[i];
      }
      std::string args = lambda + ") { return " + f.text() + "; }";
      for (std::size_t i = 0; i < at(x).data_in.size(); ++i) args += ", " + value(x, at(x).data_in[i], c);
      return "kern::formula<" + types + ">(" + args + ")";
    }
    std::vector<std::string> head;
    if (at(x).member) head.push_back("n" + id(x));
    if (names_place(*at(x).def)) head.push_back(place_text(x, c));
    else
      for (std::string& v : variables_of(*at(x).def, *at(x).node)) head.push_back(std::move(v));
    const std::string args = inputs(x, c, head);
    return callee(x) + "(" + args + ")";
  }

  /// The values several inputs of one body read, each after those it reads.
  std::vector<int> named_in(int c) {
    std::vector<int> sorted;
    std::set<int> done;
    // (a value reads another through values written in place: those are looked through)
    std::function<void(int)> inputs_first = [&](int x) {
      for (const auto& src : at(x).src) {
        const int f = src.first;
        if (f < 0 || !at(f).pure) continue;
        if (!at(f).named) { inputs_first(f); continue; }
        if (at(f).place != c || done.count(f)) continue;
        done.insert(f);
        inputs_first(f);
        sorted.push_back(f);
      }
    };
    for (int i : s.by_id) {
      if (!at(i).pure || !at(i).named || at(i).place != c || done.count(i)) continue;
      done.insert(i);
      inputs_first(i);
      sorted.push_back(i);
    }
    return sorted;
  }
  void named_values(int c, int ind) {
    for (int i : named_in(c)) {
      const std::string e = pure(i, c);
      if (c == kMember) line(ind, "auto n" + id(i) + "() { return " + e + "; }");
      else line(ind, "const auto n" + id(i) + " = [&] { return " + e + "; };");
    }
  }

  /// The statements from the input `entry` of `x` on, until the path ends. True: every way
  /// through them ends in a return (as the C++ compiler sees it).
  bool chain(int x, int entry, int c, int ind, bool continued = false) {
    struct Braces {   // (the const references declared in these statements end with them)
      std::vector<std::string>& open;
      std::size_t size;
      ~Braces() { open.resize(size); }
    } braces{refs_open, refs_open.size()};
    while (x >= 0) {
      if (at(x).own) {
        line(ind, "go" + id(x) + "(" + (at(x).exec_in.size() >= 2 ? text_literal(at(x).in[static_cast<std::size_t>(entry)].id) : std::string()) + ");");
        return false;
      }
      if (at(x).merged && !continued) return false;  // (written after the step whose paths meet here)
      continued = false;
      bool returns = false;
      const int next = statement(x, entry, c, ind, false, returns);
      if (at(x).merge >= 0) {
        x = at(x).merge;
        entry = at(x).exec_in.front();
        continued = true;
        continue;
      }
      if (next < 0) return returns;
      std::tie(x, entry) = at(x).dst[static_cast<std::size_t>(next)];
    }
    return false;
  }
  bool follow(int x, std::size_t exec_ordinal, int c, int ind) {
    const auto [t, entry] = at(x).dst[exec_ordinal];
    return t >= 0 ? chain(t, entry, c, ind) : false;
  }

  /// The call of a step: its member, the exec input it is entered through when it has several,
  /// the variable it changes, then what its inputs are given.
  std::string call(int x, int entry, int c, bool definition) {
    std::vector<std::string> head;
    if (at(x).kept()) head.push_back("n" + id(x));
    if (at(x).exec_in.size() >= 2) head.push_back(definition ? std::string("entry") : text_literal(at(x).in[static_cast<std::size_t>(entry)].id));
    if (runs_function(*at(x).def, *at(x).node)) head.push_back("*this");
    if (names_place(*at(x).def)) head.push_back(place_text(x, c));
    else
      for (std::string& v : variables_of(*at(x).def, *at(x).node)) head.push_back(std::move(v));
    const std::string args = inputs(x, c, head);
    return callee(x) + "(" + args + ")";
  }

  /// Writes the step `x`; returns the exec output (ordinal) the next statement hangs on, or -1
  /// when the path ends here or has been written. `returns`: it always ends in a return.
  int statement(int x, int entry, int c, int ind, bool definition, bool& returns) {
    order.push_back(x);
    const Info& X = at(x);
    const std::string t = X.def->type;
    const std::size_t outs = X.exec_out.size();
    returns = false;
    switch (X.form) {
      case Form::give: {
        const std::string values = inputs(x, c);
        line(ind, X.data_in.empty() ? "return;" : "return {" + values + "};");
        returns = true;
        return -1;
      }
      case Form::branch: {
        if (X.guard) {
          // The True path always returns: what the False path does follows the if (no else).
          line(ind, "if (" + value(x, X.data_in.front(), c) + ") {");
          follow(x, 0, c, ind + 1);
          line(ind, "}");
          return 1;
        }
        // if / else if / else
        bool all = true;
        std::string head = "if (";
        for (int b = x;;) {
          line(ind, head + value(b, at(b).data_in.front(), c) + ") {");
          all = follow(b, 0, c, ind + 1) && all;
          const int f = at(b).dst[1].first;
          // (the False path has nothing of its own: no wire, or straight to where paths meet)
          if (f < 0 || at(f).merged) { all = false; break; }
          if (!at(f).own && at(f).form == Form::branch && at(f).merge < 0 && !at(f).guard) {
            order.push_back(f);  // the False path is one more Branch: else if
            head = "} else if (";
            b = f;
            continue;
          }
          line(ind, "} else {");
          all = follow(b, 1, c, ind + 1) && all;
          break;
        }
        line(ind, "}");
        returns = all;
        return -1;
      }
      case Form::sequence:
        for (std::size_t k = 0; k < outs; ++k) {
          line(ind, "{");
          if (follow(x, k, c, ind + 1)) returns = true;
          line(ind, "}");
        }
        return -1;
      case Form::loop_while:
        line(ind, "while (loop(" + value(x, X.data_in.front(), c) + ")) {");
        follow(x, 0, c, ind + 1);
        line(ind, "}");
        return outs > 1 ? 1 : -1;
      case Form::loop: {
        const std::string it = "it" + id(x);
        line(ind, "for (auto " + it + " = " + call(x, entry, c, definition) + "; " + it + ".next();) {");
        follow(x, 0, c, ind + 1);
        line(ind, "}");
        return outs > 1 ? 1 : -1;
      }
      case Form::latent: {
        // what follows runs later: bodies of their own (lambdas that keep nothing but this)
        std::string open = call(x, entry, c, definition);
        open.pop_back();
        if (open.back() != '(') open += ", ";
        auto later = [&](std::size_t k, int at_ind) {
          const int target = X.dst[k].first;
          if (target < 0) return;
          const std::vector<std::string> outer = std::move(refs_open);   // ([this]: no const reference of the method in there)
          refs_open.clear();
          struct Back { std::vector<std::string>& open; const std::vector<std::string>& outer; ~Back() { open = outer; } } back{refs_open, outer};
          if (!at(target).own) named_values(at(target).place, at_ind);
          follow(x, k, at(target).own ? c : at(target).place, at_ind);
        };
        if (outs == 1) {
          line(ind, open + "[this] {");
          later(0, ind + 1);
          line(ind, "});");
          return -1;
        }
        line(ind, open + "{");
        for (std::size_t k = 0; k < outs; ++k) {
          if (X.dst[k].first < 0) continue;
          line(ind + 1, "{" + text_literal(X.out[static_cast<std::size_t>(X.exec_out[k])].id) + ", [this] {");
          later(k, ind + 2);
          line(ind + 1, "}},");
        }
        line(ind, "});");
        return -1;
      }
      case Form::test:
        line(ind, "if (" + call(x, entry, c, definition) + ") {");
        follow(x, 0, c, ind + 1);
        line(ind, "}");
        return -1;
      case Form::choice: {
        // Switch on Enum: the cases are the enum's values, by their names, and every one of them
        // is written - as C++ wants a switch over an enum to be.
        const EnumType* values = t == "flow.switch_enum" ? s.g.enumeration(X.node->param("enum")) : nullptr;
        line(ind, "switch (" + call(x, entry, c, definition) + ") {");
        for (std::size_t k = 0; k < outs; ++k) {
          const int target = X.dst[k].first;
          if (values && k < values->values.size()) {
            line(ind + 1, "case " + values->name + "::" + values->values[k] + ": {");
          } else {
            if (target < 0 || at(target).merged) continue;  // (nothing of its own on this path)
            line(ind + 1, "case " + std::to_string(k) + ": {  // " + X.out[static_cast<std::size_t>(X.exec_out[k])].id);
          }
          follow(x, k, c, ind + 2);
          line(ind + 1, "} break;");
        }
        line(ind, "}");
        return -1;
      }
      case Form::end:
        line(ind, call(x, entry, c, definition) + ";");
        return -1;
      default: break;
    }
    // a plain step
    if (t == "var.set" && X.node->param("path").empty() && !X.kept())
      if (const FunctionPin* ref = const_ref_of(x)) {
        // const Type& name = value;   a const reference: declared where it is given what it names
        line(ind, "const " + cpp_type(declared(*ref)) + "& " + ref->name + " = " + given(x, X.data_in.front(), c) + ";");
        refs_open.push_back(ref->name);
        return 0;
      }
    if (t == "var.set" || t == "var.add") {
      // Heat = value;   Cars[n4.index].Wheels[0].Slip = value;   Heat += value;
      // or, when what the node gives is read: n5.value = (Heat = value);
      const std::string where = place_text(x, c);
      const std::string set = where + (t == "var.set" ? " = " + given(x, X.data_in.front(), c) : " += " + value(x, X.data_in.front(), c));
      line(ind, X.kept() ? "n" + id(x) + "." + X.out[static_cast<std::size_t>(X.data_out.front())].id + " = (" + set + ");" : set + ";");
      return 0;
    }
    if (t == "func.call") {
      // (a call that holds an entry of a list of any length while its function may run handlers - Shape::held_calls:
      // const kern::logic::Held held_12(Cars, Cars[n4.index].Wheels); Car_step(Cars[n4.index].Wheels[0]); held_after(held_12);)
      const std::string lists = held_lists(x, c);
      if (!lists.empty()) line(ind, "const kern::logic::Held held_" + id(x) + "(" + lists + ");");
      const std::string args = call_args(x, c);
      line(ind, (X.kept() ? "n" + id(x) + " = " : std::string()) + X.node->param("function") + "(" + args + ");");
      if (!lists.empty()) line(ind, "held_after(held_" + id(x) + ");");
      return 0;
    }
    if (t == "func.call_on") {
      // func_call_on<"Fn">(target, kern::out(n7.a, n7.b), values...);   (kern::out(): nothing reads what it gave)
      std::string args = value(x, X.data_in.front(), c) + ", kern::out(";
      if (X.kept())
        for (std::size_t k = 0; k < X.data_out.size(); ++k) args += (k ? ", n" : "n") + id(x) + "." + X.out[static_cast<std::size_t>(X.data_out[k])].id;
      args += ")";
      for (std::size_t k = 1; k < X.data_in.size(); ++k) args += ", " + value(x, X.data_in[k], c);
      line(ind, "func_call_on<" + text_literal(X.node->param("function")) + ">(" + args + ");");
      return 0;
    }
    line(ind, call(x, entry, c, definition) + ";");
    return 0;
  }

  static std::string fields(const std::vector<PinDef>& pins, const std::vector<int>& which, const Graph& g) {
    std::string r;
    for (int k : which) {
      const PinDef& p = pins[static_cast<std::size_t>(k)];
      r += cpp_type(TypeRef{p.type, p.of}) + " " + p.id + " = " + literal(zero_of({p.type, p.of}, g), p.of, g) + "; ";
    }
    return r;
  }
  /// What a node's member holds of its outputs: all of a step's and an event's (a value is
  /// what its call gives - a value's member is its memory only).
  static std::vector<int> member_fields(const Info& x) { return x.pure ? std::vector<int>() : x.data_out; }
  /// The declaration of a node's member n<id>.
  static std::string member_text(const Info& x, const Graph& g) {
    const std::string id = std::to_string(x.node->id);
    const std::string base = x.def->memory && !x.event ? "kern::Node<" + id + ">" : std::string();
    if (x.def->type == "func.call") return x.node->param("function") + "Result n" + id + ";";
    if (member_fields(x).empty()) return base + " n" + id + ";";
    if (const EngineFunction* f = engine_function(x.def->type); f && f->place) {
      // (a place of the engine: its output is the place the node binds - engine_values::Place)
      std::string type = x.def->type;
      std::replace(type.begin(), type.end(), '.', '_');
      std::string r;
      for (int k : member_fields(x)) {
        const PinDef& p = x.out[static_cast<std::size_t>(k)];
        r += p.id == f->outputs[0].id ? type + "_place<" + cpp_type(TypeRef{p.type, p.of}) + "> " + p.id + " = {}; " : fields(x.out, {k}, g);
      }
      return "struct " + (base.empty() ? std::string() : ": " + base + " ") + "{ " + r + "} n" + id + ";";
    }
    return "struct " + (base.empty() ? std::string() : ": " + base + " ") + "{ " + fields(x.out, member_fields(x), g) + "} n" + id + ";";
  }
  void doc(int ind, const std::string& help) {
    std::size_t from = 0;
    while (!help.empty() && from <= help.size()) {
      const std::size_t nl = help.find('\n', from);
      const std::string text = help.substr(from, nl == std::string::npos ? std::string::npos : nl - from);
      line(ind, text.empty() ? "///" : "/// " + text);
      if (nl == std::string::npos) break;
      from = nl + 1;
    }
  }
  /// The body of an event or a function: its values published when they are read elsewhere, the
  /// values its statements share, then the statements.
  bool body(int e, int ind) {
    order.push_back(e);
    if (at(e).member) {
      std::string names;
      for (int k : at(e).data_out) names += (names.empty() ? "" : ", ") + at(e).out[static_cast<std::size_t>(k)].id;
      line(ind, "n" + id(e) + " = {" + names + "};");
    }
    // (what its steps give and its loops keep, where only its own path reads it: the call's own)
    for (int i : s.by_id)
      if (at(i).local_in == e) line(ind, member_text(at(i), s.g));
    named_values(at(e).place, ind);
    return at(e).exec_out.empty() ? false : follow(e, 0, at(e).place, ind);
  }

  static std::string struct_name(const Graph& g, const std::string& name) {
    std::string type;
    for (char ch : name) type += is_part(ch) ? ch : '_';
    if (type.empty() || is_digit(type[0])) type = "Blueprint_" + type;
    bool taken = !cpp_name_ok(type) || g.variable(type) || g.function(type) || g.enumeration(type) || g.structure(type) || g.uses_library(type);
    for (const Function& f : g.functions) taken = taken || f.name + "Result" == type;
    return taken ? type + "_Blueprint" : type;
  }

  void write(const std::string& name, bool layout = true) {
    const Graph& g = s.g;
    const std::string type = struct_name(g, name);
    cls_ = type;
    out += "// Kern Blueprint, C++ notation 1: this text and the graph in Kern Studio are one thing in two\n";
    out += "// notations, each read from the other without loss (kern/docs/blueprint_cpp.md).\n";
    out += "#include \"kern/logic/blueprint.h\"\n\n";
    // (a library: `virtual kern::Library`; what it uses, or a Blueprint uses, are bases beside that)
    out += "struct " + type + " : " + (g.library ? "virtual kern::Library" : g.uses.empty() ? "kern::Blueprint" : "virtual kern::Blueprint");
    for (const std::string& used : g.uses) out += ", virtual " + used;
    if (!g.implements.empty()) out += ", kern::Implements<" + engine_class_cpp(g.implements) + ">";  // (the interface of the engine it is the object of: its type)
    out += " {\n";
    bool own_types = false;  // (a type of a library it uses is the library's: its text has it)
    for (const EnumType& e : g.enums) own_types = own_types || e.from.empty();
    for (const StructType& st : g.structs) own_types = own_types || st.from.empty();
    bool any = false;
    auto section = [&](const char* title) {
      if (any) out += "\n";
      any = true;
      line(1, std::string("// ---- ") + title + " ----");
    };
    if (own_types) {
      section("types");
      for (const EnumType& e : g.enums) {
        if (!e.from.empty()) continue;
        doc(1, e.help);
        std::string values;
        for (const std::string& v : e.values) values += ", " + v;
        line(1, std::string(e.project ? "KERN_PROJECT_ENUM(" : "KERN_ENUM(") + e.name + values + ");");
      }
      // (the structs after the enums: a field is of a type declared above it)
      for (const StructType& st : g.structs) {
        if (!st.from.empty()) continue;
        doc(1, st.help);
        line(1, std::string(st.project ? "KERN_PROJECT_STRUCT(" : "KERN_STRUCT(") + st.name + ") {");
        for (const StructField& f : st.fields) line(2, cpp_type(f.type) + " " + f.name + " = " + literal(Value::from_json(f.value, f.type, g), f.type, g) + ";");
        line(1, "};");
      }
    }
    if (!g.variables.empty()) {
      section("variables");
      for (const Variable& v : g.variables) {
        if (!v.from.empty()) continue;  // (a constant of a library, in the one graph a Blueprint is with it: the library's text has it)
        doc(1, v.help);
        line(1, std::string(v.constant ? "KERN_CONST " : "") + cpp_type(declared(v)) + " " + v.name + " = " + literal(Value::from_json(v.value, declared(v), g), declared(v), g) + ";");
      }
    }
    if (!g.machines.empty()) {
      section("state machines");
      for (const StateMachine& m : g.machines) {
        std::string text = "kern::Machine machine" + std::to_string(m.id) + " = machine(" + text_literal(m.name) + ")";
        const std::string br = "\n" + pad(3) + ".";
        for (const State& st : m.states)
          text += br + "state(" + std::to_string(st.id) + ", " + text_literal(st.name) + ", " + place(st.x) + ", " + place(st.y) + (st.initial ? ", true)" : ")");
        for (const Transition& t : m.transitions) {
          const std::string head = std::to_string(t.id) + ", " + std::to_string(t.from) + ", " + std::to_string(t.to);
          const std::string label = t.label.empty() ? std::string() : ", " + text_literal(t.label);
          switch (t.trigger) {
            case TriggerKind::event: text += br + "on_event(" + head + ", " + text_literal(t.event) + label + ")"; break;
            case TriggerKind::timer: text += br + "after(" + head + ", " + f32_text(t.seconds) + label + ")"; break;
            case TriggerKind::condition: text += br + "when(" + head + ", " + text_literal(t.variable) + label + ")"; break;
            case TriggerKind::automatic: text += br + "automatic(" + head + label + ")"; break;
          }
        }
        line(1, text + ";");
      }
    }
    if (!named_in(kMember).empty()) {
      section("values several bodies read");
      named_values(kMember, 1);
    }
    bool own_functions = false;  // (a function of a library it uses is the library's: its text has it)
    for (const Function& f : g.functions) own_functions = own_functions || f.from.empty();
    if (own_functions) {
      section("functions");
      bool first = true;
      for (const Function& f : g.functions) {
        if (!f.from.empty()) continue;  // (a function of a library: the library's text has it)
        int e = -1;
        for (int i : s.by_id)
          if (at(i).def->type == "func.entry" && at(i).node->param("function") == f.name) e = i;
        if (!first) out += "\n";
        first = false;
        if (!f.outputs.empty()) {
          std::string members;
          for (const FunctionPin& p : f.outputs) members += cpp_type(declared(p)) + " " + p.name + " = " + literal(Value::from_json(p.value, declared(p), g), declared(p), g) + "; ";
          line(1, "struct " + f.name + "Result { " + members + "};");
        }
        doc(1, f.help);
        std::string args;
        // (an input by value has its default; a reference is the place the call names: Car& car, const Car& car)
        for (const FunctionPin& p : f.inputs)
          args += (args.empty() ? "" : ", ") +
                  (p.ref ? std::string(p.constant ? "const " : "") + cpp_type(declared(p)) + "& " + p.name
                         : cpp_type(declared(p)) + " " + p.name + " = " + literal(Value::from_json(p.value, declared(p), g), declared(p), g));
        if (f.external) {
          // (a function of another Blueprint: what it looks like - it is called on an actor)
          line(1, (f.remote.empty() ? std::string("KERN_EXTERN ") : "KERN_EXTERN_AS(" + text_literal(f.remote) + ") ") + (f.outputs.empty() ? std::string("void") : f.name + "Result") + " " + f.name + "(" + args + ");");
          continue;
        }
        line(1, (f.exported.empty() ? std::string() : "KERN_EXPORT_AS(" + text_literal(f.exported) + ", " + text_literal(f.wire) + ") ") +
                    (f.job < 0 ? std::string() : "KERN_JOB_AS(" + std::to_string(f.job) + ") ") + std::string(f.overrides ? "KERN_OVERRIDE " : "") + std::string(f.pure ? "KERN_PURE " : "") +
                    (f.outputs.empty() ? std::string("void") : f.name + "Result") + " " + f.name + "(" + args + ") {");
        // (its local variables: every call starts with them as they stand here)
        for (const FunctionPin& l : f.locals)
          if (!l.ref) line(2, cpp_type(declared(l)) + " " + l.name + " = " + literal(Value::from_json(l.value, declared(l), g), declared(l), g) + ";");
        // (a path that ends without a Return gives the outputs' defaults)
        if (!body(e, 2) && !f.outputs.empty()) line(2, "return {};");
        line(1, "}");
      }
    }
    bool events = false;
    for (int i : s.by_id) {
      if (!at(i).event || at(i).def->type == "func.entry") continue;
      if (!events) section("events");
      else out += "\n";
      events = true;
      line(1, "KERN_EVENT(on" + id(i) + ", " + callee(i) + ")");
      std::string args;
      for (int k : at(i).data_out) args += (args.empty() ? "" : ", ") + cpp_type(TypeRef{at(i).out[static_cast<std::size_t>(k)].type, at(i).out[static_cast<std::size_t>(k)].of}) + " " + at(i).out[static_cast<std::size_t>(k)].id;
      line(1, "void on" + id(i) + "(" + args + ") {");
      body(i, 2);
      line(1, "}");
    }
    bool steps = false;
    for (int i : s.by_id) {
      if (!at(i).own) continue;
      if (!steps) section("steps several wires lead to (or none)");
      else out += "\n";
      steps = true;
      const int c = at(i).place;
      line(1, "void go" + id(i) + (at(i).exec_in.size() >= 2 ? "(Text entry) {" : "() {"));
      named_values(c, 2);
      bool returns = false;
      const int next = statement(i, at(i).exec_in.empty() ? 0 : at(i).exec_in.front(), c, 2, true, returns);
      if (at(i).merge >= 0) chain(at(i).merge, at(at(i).merge).exec_in.front(), c, 2, true);
      else if (next >= 0) follow(i, static_cast<std::size_t>(next), c, 2);
      line(1, "}");
    }
    bool loose = false;
    for (int i : s.by_id) loose = loose || (at(i).pure && at(i).readers.empty());
    if (loose) {
      section("values nothing reads");
      line(1, "void detached() {");
      named_values(s.detached, 2);
      for (int i : s.by_id)
        if (at(i).pure && at(i).readers.empty()) {
          const std::string e = pure(i, s.detached);
          line(2, "(void)" + e + ";");
        }
      line(1, "}");
    }
    bool members = false;
    for (int i : s.by_id) {
      if (!at(i).member) continue;
      if (!members) section("what nodes give and keep");
      members = true;
      line(1, member_text(at(i), g));
    }
    out += "};\n";
    if (!layout) return;
    // Where the nodes are in the graph view, and what is noted on them: in the order the text
    // names them.
    out += "\nKERN_LAYOUT(" + type + ") {\n";
    for (int x : order) {
      const Node& node = *at(x).node;
      line(1, "node(" + std::to_string(node.id) + ", " + place(node.x) + ", " + place(node.y) + (node.comment.empty() ? std::string() : ", " + text_literal(node.comment)) + ");");
    }
    for (const CommentBox& c : g.comments) {
      char color[24] = "";
      if (c.color) std::snprintf(color, sizeof color, ", 0x%06x", c.color & 0xffffffu);
      line(1, "box(" + std::to_string(c.id) + ", " + place(c.x) + ", " + place(c.y) + ", " + place(c.w) + ", " + place(c.h) + ", " + text_literal(c.text) + color + ");");
    }
    line(1, "next_id(" + std::to_string(g.next_id) + ");");
    out += "}\n";
  }
};

// ---------------------------------------------------------------------------
// reading

/// The interfaces of the engine, as a text names them: "kern::App, kern::ShaderExtension ...".
std::string interface_names() {
  std::string r;
  for (const EngineInterface& i : engine_interfaces()) r += (r.empty() ? "" : ", ") + std::string(i.cpp);
  return r.empty() ? "this build has none" : "it has " + r;
}
const char* const kTypes = "a type (bool, i8 ... u64, f32, f64, Vector, Text, Actor, an enum or a struct of the Blueprint, List<one of them>, Map<key, value> or Set<key>) expected, not ";
const char* const kListTypes = "List<bool>, List<i8> ... List<u64>, List<f32>, List<f64>, List<Vector>, List<Text>, List<Actor>, List<an enum> or List<a struct of the Blueprint>";

struct Tok {
  enum Kind : u8 { id, number, text, punct, doc, end } kind = end;
  std::string s;            // the name, the digits, the text's content, the punctuation, the doc line
  bool real = false;        // number: has a point or an exponent
  char suffix = 0;          // number: 'f' (0.5f: an f32), 'u' (7u: unsigned) - C++'s suffixes the notation writes
  std::size_t begin = 0, stop = 0;
  int line = 1, col = 1;
};

struct Reader {
  std::string_view text;
  const Library& lib;
  std::vector<Tok> toks;
  std::size_t p = 0;
  std::string error;

  // what the text declares
  Graph g;
  std::string name;
  std::unordered_map<std::string, const NodeDef*> node_fns;
  struct MemberDecl {
    bool memory = false, result = false;
    std::string result_of;
    std::string local;  // declared in this function's body (a local of its method), not in the class
    std::vector<std::pair<std::string, TypeRef>> fields;
    std::vector<std::string> places;  // (per field: the node whose place it is - <node>_place<Type> - or empty)
    std::size_t tok = 0;
  };
  std::map<u32, MemberDecl> members;
  std::map<std::string, std::pair<std::vector<std::pair<std::string, TypeRef>>, std::vector<Value>>> results;  // function -> its Result struct
  struct Item {  // a body, read in the second pass
    enum Kind : u8 { shared, function, event, go, loose } kind = shared;
    std::size_t open = 0;        // the token after its "{"
    u32 id = 0;                  // shared, event, go
    std::string fn;              // function: its name; event: the node's function
    std::vector<std::string> params;                    // event: its settings
    std::vector<std::pair<std::string, TypeRef>> args;  // event: the method's parameters
    bool entry = false;          // go: takes the exec input it is entered through
    std::size_t tok = 0;
  };
  std::vector<Item> items;

  // the nodes, in the order the text names them
  struct Made {
    Node node;
    const NodeDef* def = nullptr;
    std::vector<PinDef> in, out;
    u32 declared = 0;
    std::size_t tok = 0;
    int body = 0, column = 0, row = 0;
    bool pure = false;
  };
  std::vector<Made> made;
  std::unordered_map<u32, int> declared;
  struct Src {
    bool literal = false;
    Value value;
    int node = -1;      // a node of this text, by the order it was made in
    u32 id = 0;         // or a node by its name n<id>
    bool call = false;  // n<id>(): a value with a name
    std::string pin;    // empty: its one output
    bool cast = false;
    PinType to = kFloat;
    std::string of;     // a value written out: of which enum (when it is an enum's)
    u32 count = 0;      // a value written out: a list of a fixed length (Fixed<T, N>{...}), N
    std::size_t tok = 0;
    bool root = false;  // the expression is one new value node (what a name can be given to)
    std::size_t moved = 0;  // std::move(value): the token it stands at, plus one
  };
  struct DataWire { int to; std::string in; Src from; };
  struct ExecWire { int from; std::string out; int to; u32 to_id; std::string in; std::size_t tok; };
  /// An exec output that waits for its wire. node < 0 (kGone): a path that has ended in the graph
  /// where C++ would go on with the next statement (after a wait, a Sequence, go<id>()).
  struct End { int node; std::string out; };
  using Ends = std::vector<End>;
  static constexpr int kGone = -2;
  static Ends gone() { return {{kGone, std::string()}}; }
  std::vector<DataWire> data_wires;
  std::vector<std::size_t> moves;  // every std::move( of the text (its token)
  std::vector<ExecWire> exec_wires;
  std::set<int> published;  // events / entries (made index) whose method begins with "n<id> = {...};"

  // while a body is read
  struct Scope {
    int root = -1;                       // the event / entry node whose parameters can be read here
    const Function* function = nullptr;  // its function: return gives values here
    bool entry = false;                  // the first statement may take "entry" (a go method's exec input)
    u32 go = 0;                          // the id the first statement's node gets
    bool first = true;                   // no statement yet
    int body = 0, column = 0, row = 0;
  } scope;
  bool entry_now = false;
  int bodies = 0;
  /// The const references of the function whose body is read that are named where the text stands (`const Type& name =
  /// value;` above, in these braces or around them): a const reference is read from where it is declared to the end of its
  /// braces, as C++ reads it.
  std::vector<std::string> refs_open;

  const Graph* before = nullptr;  // apply_cpp: the Blueprint this text changes

  const Blueprints* all = nullptr;  // the Blueprints of the project: where the libraries the text names are found
  bool project_given = false;       // (the project's Blueprints were given - not only the engine's libraries)
  Reader(std::string_view t, const Library& l, const Blueprints* blueprints = nullptr) : text(t), lib(l), all(blueprints) {}

  // ---- tokens ----
  /// Where the reader stands: for the one case it gives up without having said why (a mistake of the reader - the
  /// text's author at least learns where).
  std::string where() const {
    if (toks.empty()) return "its first character";
    const Tok& t = toks[std::min(p, toks.size() - 1)];
    return "line " + std::to_string(t.line) + ", column " + std::to_string(t.col);
  }
  bool fail(std::size_t tok, const std::string& why) {
    if (error.empty()) {
      const Tok& t = toks[std::min(tok, toks.size() - 1)];
      error = "line " + std::to_string(t.line) + ", column " + std::to_string(t.col) + ": " + why;
    }
    return false;
  }
  bool failed() const { return !error.empty(); }
  bool lex() {
    std::size_t i = 0;
    int line = 1, col = 1;
    auto step_over = [&](std::size_t count) {
      for (std::size_t k = 0; k < count && i < text.size(); ++k, ++i) {
        if (text[i] == '\n') { ++line; col = 1; } else ++col;
      }
    };
    auto bad = [&](Tok t, const std::string& why) {
      toks.push_back(std::move(t));
      return fail(toks.size() - 1, why);
    };
    while (i < text.size()) {
      const char c = text[i];
      if (c == ' ' || c == '\t' || c == '\r' || c == '\n') { step_over(1); continue; }
      Tok t;
      t.begin = i;
      t.line = line;
      t.col = col;
      if (c == '#') {  // (#include: nothing of the Blueprint)
        while (i < text.size() && text[i] != '\n') step_over(1);
        continue;
      }
      if (c == '/' && i + 1 < text.size() && text[i + 1] == '/') {
        const bool is_doc = i + 2 < text.size() && text[i + 2] == '/' && !(i + 3 < text.size() && text[i + 3] == '/');
        std::size_t e = i;
        while (e < text.size() && text[e] != '\n') ++e;
        if (is_doc) {
          std::size_t b = i + 3;
          if (b < e && text[b] == ' ') ++b;
          t.kind = Tok::doc;
          t.s = std::string(text.substr(b, e - b));
          if (!t.s.empty() && t.s.back() == '\r') t.s.pop_back();
          t.stop = e;
          toks.push_back(t);
        }
        step_over(e - i);
        continue;
      }
      if (c == '/' && i + 1 < text.size() && text[i + 1] == '*') {
        const std::size_t e = text.find("*/", i + 2);
        if (e == std::string_view::npos) return bad(t, "this comment does not end");
        step_over(e + 2 - i);
        continue;
      }
      if (is_start(c)) {
        std::size_t e = i;
        while (e < text.size() && is_part(text[e])) ++e;
        t.kind = Tok::id;
        t.s = std::string(text.substr(i, e - i));
        t.stop = e;
        toks.push_back(t);
        step_over(e - i);
        continue;
      }
      if (is_digit(c) || (c == '.' && i + 1 < text.size() && is_digit(text[i + 1]))) {
        std::size_t e = i;
        t.kind = Tok::number;
        if (c == '0' && e + 1 < text.size() && (text[e + 1] == 'x' || text[e + 1] == 'X')) {
          e += 2;
          while (e < text.size() && std::isxdigit(static_cast<unsigned char>(text[e]))) ++e;
        } else {
          while (e < text.size() && is_digit(text[e])) ++e;
          if (e < text.size() && text[e] == '.') {
            t.real = true;
            ++e;
            while (e < text.size() && is_digit(text[e])) ++e;
          }
          if (e < text.size() && (text[e] == 'e' || text[e] == 'E')) {
            std::size_t k = e + 1;
            if (k < text.size() && (text[k] == '+' || text[k] == '-')) ++k;
            if (k < text.size() && is_digit(text[k])) {
              while (k < text.size() && is_digit(text[k])) ++k;
              e = k;
              t.real = true;
            }
          }
        }
        t.s = std::string(text.substr(i, e - i));
        if (e < text.size() && t.real && (text[e] == 'f' || text[e] == 'F')) t.suffix = 'f', ++e;          // (0.5f: an f32)
        else if (e < text.size() && !t.real && (text[e] == 'u' || text[e] == 'U')) t.suffix = 'u', ++e;   // (7u: unsigned)
        t.stop = e;
        if (e < text.size() && is_part(text[e]))
          return bad(t, "a number cannot go on with \"" + std::string(1, text[e]) + "\" (a floating number has f or nothing - 0.5f, 0.5 -, a whole one u or nothing)");
        toks.push_back(t);
        step_over(e - i);
        continue;
      }
      if (c == '"') {
        std::size_t e = i + 1;
        t.kind = Tok::text;
        bool closed = false;
        while (e < text.size() && text[e] != '\n') {
          const char ch = text[e];
          if (ch == '"') { closed = true; ++e; break; }
          if (ch != '\\') { t.s += ch; ++e; continue; }
          if (e + 1 >= text.size()) break;
          const char esc = text[e + 1];
          e += 2;
          if (esc == 'n') t.s += '\n';
          else if (esc == 't') t.s += '\t';
          else if (esc == 'r') t.s += '\r';
          else if (esc == '"' || esc == '\\' || esc == '\'') t.s += esc;
          else if (esc >= '0' && esc <= '7') {
            int v = esc - '0';
            for (int k = 0; k < 2 && e < text.size() && text[e] >= '0' && text[e] <= '7'; ++k) v = v * 8 + (text[e++] - '0');
            t.s += static_cast<char>(v);
          } else {
            return bad(t, std::string("a text cannot contain \\") + esc + " (write \\n, \\t, \\r, \\\", \\\\ or an octal \\ooo)");
          }
        }
        t.stop = e;
        if (!closed) return bad(t, "this text does not end (\" is missing)");
        toks.push_back(t);
        step_over(e - i);
        continue;
      }
      static const char* const kTwo[] = {"::", "->", "+=", "&&", "||", "==", "!=", "<=", ">="};
      t.kind = Tok::punct;
      t.s = std::string(1, c);
      for (const char* two : kTwo)
        if (text.substr(i, 2) == two) t.s = two;
      t.stop = i + t.s.size();
      toks.push_back(t);
      step_over(t.s.size());
    }
    Tok e;
    e.begin = e.stop = text.size();
    e.line = line;
    e.col = col;
    toks.push_back(e);
    return true;
  }
  const Tok& peek(std::size_t ahead = 0) const { return toks[std::min(p + ahead, toks.size() - 1)]; }
  bool is(std::string_view s, std::size_t ahead = 0) const {
    const Tok& t = peek(ahead);
    return (t.kind == Tok::punct || t.kind == Tok::id) && t.s == s;
  }
  bool accept(std::string_view s) {
    if (!is(s)) return false;
    ++p;
    return true;
  }
  static std::string shown(const Tok& t) {
    if (t.kind == Tok::end) return "the end of the text";
    if (t.kind == Tok::text) return "a text";
    if (t.kind == Tok::doc) return "a /// comment";
    return "\"" + t.s + "\"";
  }
  bool expect(std::string_view s, const std::string& why = {}) {
    if (accept(s)) return true;
    return fail(p, "\"" + std::string(s) + "\" expected" + (why.empty() ? std::string() : " " + why) + ", not " + shown(peek()));
  }
  bool word(std::string& out, const std::string& what) {
    if (peek().kind != Tok::id) return fail(p, what + " expected, not " + shown(peek()));
    out = toks[p++].s;
    return true;
  }
  bool integer(i64& out, const std::string& what) {
    const bool minus = accept("-");
    if (peek().kind != Tok::number || peek().real) return fail(p, what + " (a whole number) expected, not " + shown(peek()));
    out = static_cast<i64>(std::strtoull(toks[p++].s.c_str(), nullptr, 0));
    if (minus) out = -out;
    return true;
  }
  bool number(f64& out, const std::string& what) {
    const bool minus = accept("-");
    if (peek().kind != Tok::number) return fail(p, what + " (a number) expected, not " + shown(peek()));
    const Tok& t = toks[p++];
    out = t.real ? std::strtod(t.s.c_str(), nullptr) : static_cast<f64>(std::strtoull(t.s.c_str(), nullptr, 0));
    if (minus) out = -out;
    return true;
  }
  bool string(std::string& out, const std::string& what) {
    if (peek().kind != Tok::text) return fail(p, what + " (a text in quotes) expected, not " + shown(peek()));
    out = toks[p++].s;
    return true;
  }
  /// Skips to the token after the "}" that closes the "{" just read.
  bool skip_block() {
    int depth = 1;
    while (peek().kind != Tok::end) {
      if (is("{")) ++depth;
      else if (is("}") && --depth == 0) { ++p; return true; }
      ++p;
    }
    return fail(p, "\"}\" is missing");
  }

  // ---- literals ----
  /// The fields of a struct by their names: "Name, Type, Damage".
  static std::string field_names(const StructType& s) {
    std::string all;
    for (const StructField& f : s.fields) all += (all.empty() ? "" : ", ") + f.name;
    return all;
  }
  /// A literal: true, 12, -0.5, "text", Vector{x, y, z}, Actor{n}. False (nothing read): none here.
  /// A value written out. `of`: which enum or struct it is of, when it is one's value (or a list
  /// of them).
  bool literal_here(Value& v, std::string* of = nullptr, u32* count = nullptr) {
    const Tok& t = peek();
    if (of) of->clear();
    if (t.kind == Tok::id && t.s == "Object" && is("<", 1)) {
      // Object<kern::App>{}: no object - the one object a text writes out (no number becomes one)
      TypeRef o;
      if (!type_here(o) || !expect("{", "(no object is " + cpp_type(o) + "{})") || !expect("}")) return true;
      v = Value::zero(PinType::object);
      if (of) *of = o.of;
      return true;
    }
    if (t.kind == Tok::id && t.s == "Callback" && is("<", 1)) {
      // Callback<Float(Float, Float)>{}: unbound - the one Callback a text writes out
      TypeRef c;
      if (!type_here(c) || !expect("{", "(an unbound Callback is " + cpp_type(c) + "{})") || !expect("}")) return true;
      v = Value::zero(PinType::callback);
      if (of) *of = c.of;
      return true;
    }
    if (t.kind == Tok::id && is("{", 1) && g.structure(t.s)) {
      // Weapon{"Knife", Kind::Melee, 25.0}: a value for every field, in their order
      const StructType s = *g.structure(t.s);
      const std::string all = s.name + " has " + std::to_string(s.fields.size()) + " field(s) (" + field_names(s) + "): " + s.name + "{...} gives a value for each, in that order";
      p += 2;
      std::vector<Value> held;
      for (const StructField& f : s.fields) {
        if (is("}") || (!held.empty() && !accept(","))) { fail(p, all); return true; }
        Value item;
        if (!typed_literal(f.type, item, s.name + "." + f.name)) return true;
        held.push_back(std::move(item));
      }
      if (!is("}")) { fail(p, all); return true; }
      ++p;
      v = Value::structure(std::move(held));
      if (of) *of = s.name;
      return true;
    }
    if (t.kind == Tok::id && is("::", 1) && g.enumeration(t.s)) {
      // Mode::Open
      const EnumType& e = *g.enumeration(t.s);
      p += 2;
      std::string name;
      const std::size_t at = p;
      if (!word(name, "a value of " + e.name)) return true;
      const i64 index = enums::find(e.values, name);
      if (index < 0) {
        std::string all;
        for (const std::string& x : e.values) all += (all.empty() ? "" : ", ") + x;
        fail(at, e.name + " has no value \"" + name + "\" (" + all + ")");
        return true;
      }
      v = Value::enumeration(index);
      if (of) *of = e.name;
      return true;
    }
    if (t.kind == Tok::text) { v = Value::text(toks[p++].s); return true; }
    if (t.kind == Tok::id && (t.s == "true" || t.s == "false")) { v = Value::boolean(toks[p++].s == "true"); return true; }
    const bool minus = is("-") && peek(1).kind == Tok::number;
    if (t.kind == Tok::number || minus) {
      if (minus) ++p;
      const Tok& n = toks[p++];
      // (a literal has its type as in C++: 0.5f an f32, 0.5 an f64; a whole number - 7, 7u - is the whole number it
      // says: a place, a pin takes it where its type holds it exactly - typed_literal, literal_for)
      if (n.real) {
        if (n.suffix == 'f') {
          f32 x = 0;
          x = static_cast<f32>(scan::real(n.s, true).value);   // (read as an f32 - rounded once, as C++ reads 0.1f: the engine's own reader, nodes.h)
          v = Value::of_number(minus ? -x : x);
        } else {
          f64 x = scan::real(n.s, false).value;
          v = Value::of_number(minus ? -x : x);
        }
      } else {
        const u64 x = std::strtoull(n.s.c_str(), nullptr, 0);
        if (minus) {
          if (x > (u64{1} << 63)) { fail(p - 1, "-" + n.s + " is below what a whole number holds"); return true; }
          i64 r = static_cast<i64>(0 - x);
          // (i64's smallest has no literal in C++: -9223372036854775807 - 1)
          if (x == 9223372036854775807ull && is("-") && peek(1).kind == Tok::number && peek(1).s == "1" && !peek(1).real) p += 2, r = std::numeric_limits<i64>::min();
          v = Value::of_number(r);
        } else {
          v = x > static_cast<u64>(std::numeric_limits<i64>::max()) || n.suffix == 'u' ? Value::of_number(x) : Value::of_number(static_cast<i64>(x));
        }
      }
      return true;
    }
    if (t.kind == Tok::id && t.s == "std" && is("::", 1) && is("numeric_limits", 2) && is("<", 3) && (is("f32", 4) || is("f64", 4)) && is(">", 5) && is("::", 6)) {
      // (inf and NaN: no literal in C++ - std::numeric_limits<f32>::infinity(), ::quiet_NaN(), a - before it)
      const bool single = is("f32", 4);
      p += 7;
      const bool inf = accept("infinity");
      if (!inf && !accept("quiet_NaN")) { fail(p, "std::numeric_limits<" + std::string(single ? "f32" : "f64") + ">::infinity() or ::quiet_NaN()"); return true; }
      if (!expect("(") || !expect(")")) return true;
      v = single ? Value::of_number(inf ? std::numeric_limits<f32>::infinity() : std::numeric_limits<f32>::quiet_NaN())
                 : Value::of_number(inf ? std::numeric_limits<f64>::infinity() : std::numeric_limits<f64>::quiet_NaN());
      return true;
    }
    if (t.kind == Tok::id && t.s == "Vector" && is("{", 1)) {
      p += 2;
      f64 x = 0, y = 0, z = 0;
      if (!number(x, "x") || !expect(",") || !number(y, "y") || !expect(",") || !number(z, "z") || !expect("}")) return true;
      v = Value::vector(Vec3{static_cast<f32>(x), static_cast<f32>(y), static_cast<f32>(z)});
      return true;
    }
    if (t.kind == Tok::id && t.s == "Vector2" && is("{", 1)) {
      p += 2;
      f64 x = 0, y = 0;
      if (!number(x, "x") || !expect(",") || !number(y, "y") || !expect("}")) return true;
      v = Value::vector2(Vec2{static_cast<f32>(x), static_cast<f32>(y)});
      return true;
    }
    if (t.kind == Tok::id && old_number_name(t.s)) {
      fail(p, "\"" + t.s + "\" is a number of the time before the number types: the types are C++'s - bool, i8 ... u64, f32, f64");
      return true;
    }
    if (t.kind == Tok::id && (t.s == "Map" || t.s == "Set") && is("<", 1)) {
      // Map<Int, Float>{{1, 2.5}, {3, 4.0}}, Set<Int>{1, 3}: the entries in their order
      TypeRef keyed;
      if (!type_here(keyed)) return true;
      if (!expect("{", "(a map written out is " + cpp_type(keyed) + "{...})")) return true;
      const TypeRef key = key_type(keyed), value = keyed.type == PinType::map ? value_type(keyed) : TypeRef{};
      v = Value::zero(keyed.type);
      while (!is("}")) {
        const bool pair = keyed.type == PinType::map;
        if (pair && !expect("{", "(an entry of a map is {key, value})")) return true;
        Value k, x;
        if (!typed_literal(key, k, "a key")) return true;
        if (pair && (!expect(",") || !typed_literal(value, x, "a value") || !expect("}"))) return true;
        const MapKey mk = key_of(k);
        if (v.keyed().contains(mk)) {
          fail(p, "the key " + literal(k, key, g) + " is said twice");
          return true;
        }
        v.own_entries().try_emplace(mk, std::move(x));
        if (!accept(",")) break;
      }
      if (!expect("}")) return true;
      if (of) *of = keyed.of;
      return true;
    }
    if (t.kind == Tok::id && t.s == "Actor" && is("{", 1)) {
      // Actor{}: none - the one actor a text writes out (an actor comes from its world: no number becomes one)
      p += 2;
      if (!is("}")) {
        fail(p, "an actor is no number: the one actor a text writes is Actor{} (none) - one comes from its world (Self, Find Actor, Spawn Actor, an event)");
        return true;
      }
      expect("}");
      v = Value::zero(PinType::actor);
      return true;
    }
    if (t.kind == Tok::id && (t.s == "List" || t.s == "Fixed") && is("<", 1)) {
      // List<Float>{1.0, 2.5} - and a list of a fixed length: Fixed<Float, 3>{1.0, 2.5} (what it
      // does not say is the zero of its entries, as in C++; it says no more than it has)
      TypeRef list;
      const std::size_t at = p;
      if (!type_here(list)) return true;
      if (!expect("{", "(a list written out is " + cpp_type(list) + "{...})")) return true;
      json::Value items = json::Value::array();
      std::vector<Value> structs;
      std::size_t said = 0;
      while (!is("}")) {
        Value item;
        if (!typed_literal({element_of(list.type), list.of}, item, "a list's item")) return true;
        if (list.type == PinType::structure_list) structs.push_back(std::move(item));
        else items.push(item.to_json());
        ++said;
        if (!accept(",")) break;
      }
      if (!expect("}")) return true;
      if (list.count && said > list.count) {
        fail(at, cpp_type(list) + " has " + std::to_string(list.count) + " entries: this says " + std::to_string(said));
        return true;
      }
      v = list.type == PinType::structure_list ? Value::structures(std::move(structs)) : Value::from_json(items, list.type);
      if (list.count && !count) {
        // (a value on its way through a pin is a list: only a place is declared with a length - and an
        // input whose type has one, Reader::bind)
        fail(at, "a list of a fixed length is what a place is declared as - a value written out is " + cpp_type(TypeRef{list.type, list.of}) + "{...}");
        return true;
      }
      if (list.count) v = fitted(std::move(v), list, g);
      if (of) *of = list.of;
      if (count) *count = list.count;
      return true;
    }
    return false;
  }
  /// A number written out, for a place or a pin of the number type `want`: C++'s literal of that number. A whole
  /// number becomes any number type that holds it exactly (u8 x = 200; f32 x = 1;), an f32 an f64 (exact), an f64 an
  /// f32 where the f32 is that same number (f32 x = 0.5;) - nothing is rounded that the text does not round itself:
  /// 0.1 is no f32 (0.1f is), 300 no u8, 2.5 no whole number. (Lists: each entry so.)
  bool literal_for(PinType want, Value& v, std::size_t at, const std::string& what) {
    // (a list written out names its type - List<i64>{1}: one of another type is no value of this one, as in C++)
    if (is_list(want) && is_list(v.type) && want != v.type)
      return fail(at, what + ": this is " + cpp_type(TypeRef{v.type, {}}) + ", but " + cpp_type(TypeRef{want, {}}) + " is needed (like " + cpp_type(TypeRef{want, {}}) + "{})");
    if (!is_number(want) || !is_number(v.type) || v.type == want || v.type == PinType::boolean || want == PinType::boolean) return true;
    const Value r = v.converted(want);
    const bool exact = r.converted(v.type).bits() == v.bits() && !(is_floating(v.type) && !is_floating(want)) && (!is_floating(v.type) || v.as<f64>() == v.as<f64>());
    if (!exact)
      return fail(at, what + ": " + literal(v) + " is no " + std::string(pin_type_name(want)) +
                          (want == PinType::f32 && v.type == PinType::f64 ? " (it is an f64: the f32 nearest it is written with f - " + literal(r) + ")" : std::string()));
    v = r;
    return true;
  }
  /// A literal for a place of type `want` (literal_for: a number C++ writes for it).
  bool typed_literal(const TypeRef& want, Value& out, const std::string& what) {
    const std::size_t at = p;
    Value v;
    std::string of;
    u32 count = 0;
    if (!literal_here(v, &of, &count)) return fail(p, what + ": a value of type " + cpp_type(want) + " expected, not " + shown(peek()));
    if (failed()) return false;
    if (of.empty() && !literal_for(want.type, v, at, what)) return false;
    if (want.count && !count && v.type == want.type && of == want.of) {
      // A list written out, for a place of a fixed length: the place's entries (C++ takes it the same
      // way; the text of the graph says Fixed<Float, 3>{...}). It says no more than the place has.
      if (v.size() > want.count) return fail(at, what + ": " + cpp_type(want) + " has " + std::to_string(want.count) + " entries: this says " + std::to_string(v.size()));
      v = fitted(std::move(v), want, g);
      count = want.count;
    }
    if (v.type != want.type || of != want.of || count != want.count)
      return fail(at, what + ": this is " + cpp_type(TypeRef{v.type, of, count}) + ", but " + cpp_type(want) + " is needed (like " + literal(zero_of(want, g), want, g) + ")");
    out = v;
    return true;
  }

  /// kern::App, kern::physics::World: a class of the engine by its C++ name - as a Blueprint names it ("App",
  /// "physics_World": engine_class_name).
  bool engine_class_here(std::string& out) {
    if (!expect("kern", "(a class of the engine: kern::App)") || !expect("::")) return false;
    std::string cpp = "kern";
    do {
      std::string part;
      if (!word(part, "a class of the engine")) return false;
      cpp += "::" + part;
    } while (accept("::"));
    out = engine_class_name(cpp);
    return true;
  }

  // ---- the first pass: what the struct declares ----
  /// A type: Float, an enum or a struct the Blueprint has declared, List<one of them>.
  bool type_here(TypeRef& t) {
    t = {};
    if (peek().kind != Tok::id) return false;
    if (type_of_cpp(peek().s, t.type)) { ++p; return true; }
    if (g.enumeration(peek().s) || g.structure(peek().s)) {
      t.type = g.enumeration(peek().s) ? PinType::enumeration : PinType::structure;
      t.of = toks[p++].s;
      return true;
    }
    if (is("Object") && is("<", 1)) {
      // Object<kern::App>: an object of the engine of that class (kern/docs/engine_object.md)
      p += 2;
      std::string of;
      if (!engine_class_here(of)) return false;
      if (!engine_class(of)) return fail(p - 1, "Object<" + engine_class_cpp(of) + ">: the engine has no class " + of + " a Blueprint holds objects of");
      t = {PinType::object, of};
      return expect(">");
    }
    if (is("Callback") && is("<", 1)) {
      // Callback<Float(Float, Float)>: a function of a library the engine calls (Make Callback), its signature -
      // what it gives (void: nothing) and what it is handed: Bools, Ints, Floats, Vectors, Int64s
      const std::size_t at = p;
      p += 2;
      TypeRef r{PinType::exec, {}};
      if (!accept("void") && (!type_here(r) || !callback_type_ok(r.type) || r.count)) return fail(at + 2, "a Callback gives a number (bool, i8 ... u64, f32, f64), a Vector or nothing: Callback<f32(f32, f32)>, Callback<void(Int)>");
      if (!expect("(")) return false;
      std::vector<TypeRef> in;
      while (!is(")")) {
        if (!in.empty() && !expect(",")) return false;
        TypeRef a;
        if (!type_here(a) || !callback_type_ok(a.type) || a.count) return fail(p, "the engine hands a Callback Bools, Ints, Floats, Vectors and Int64s");
        in.push_back(a);
      }
      ++p;
      t = {PinType::callback, callback_of(r, in)};
      return expect(">");
    }
    if ((is("Map") || is("Set")) && is("<", 1)) {
      // Map<Int, Float>: values under keys; Set<Int>: keys - in the order the keys came. A key is a
      // Bool, an Int, an Int64, an enum's value or a Text; a value any type but a map or a set.
      const bool map = is("Map");
      const std::size_t at = p;
      p += 2;
      TypeRef key, value;
      if (!type_here(key) || !key_type_ok(key.type) || key.count) return fail(at + 2, "the keys of a map or a set are bool, a whole number (i8 ... u64), Text or an enum");
      if (map) {
        if (!expect(",")) return false;
        if (!type_here(value) || is_keyed(value.type) || value.count)
          return fail(p, "the values of a map are a type a variable can be, but no map, set or list of a fixed length");
      }
      t = {map ? PinType::map : PinType::set, keyed_of(key, map ? &value : nullptr)};
      return expect(">");
    }
    if ((is("List") || is("Fixed")) && is("Object", 2) && is("<", 3)) {
      // List<Object<kern::App>>: a list of objects of the engine of one class (Fixed<Object<kern::App>, 4>: of a fixed length)
      const bool fixed = is("Fixed");
      p += 2;
      TypeRef item;
      if (!type_here(item)) return false;
      t = {PinType::object_list, item.of};
      if (fixed) {
        if (!expect(",")) return false;
        const Tok length = peek();
        const u64 entries = length.kind == Tok::number && !length.real ? std::strtoull(length.s.c_str(), nullptr, 10) : 0;
        if (entries < 1 || entries > kLongestFixed) return fail(p, "a list of a fixed length has 1 to " + std::to_string(kLongestFixed) + " entries: Fixed<f32, 16>");
        ++p;
        t.count = static_cast<u32>(entries);
      }
      return expect(">");
    }
    if ((is("List") || is("Fixed")) && is("<", 1)) {
      // List<Float>: a list of values of one type. Fixed<Float, 16>: one of a fixed length - what a
      // place is declared as (a variable, a field, an input, an output, a local variable).
      const bool fixed = is("Fixed");
      const Tok inner = peek(2);
      PinType item = kFloat;
      const bool value = inner.kind == Tok::id && type_of_cpp(inner.s, item);
      const bool of_enum = inner.kind == Tok::id && g.enumeration(inner.s), of_struct = inner.kind == Tok::id && g.structure(inner.s);
      if ((!value && !of_enum && !of_struct) || !is(fixed ? "," : ">", 3)) return fail(p + 2, shown(inner) + " is no type a list holds: a list is " + kListTypes);
      p += 4;
      t = value ? TypeRef{list_of(item), {}} : TypeRef{of_enum ? PinType::enumeration_list : PinType::structure_list, inner.s};
      if (!fixed) return true;
      const Tok length = peek();
      const u64 entries = length.kind == Tok::number && !length.real ? std::strtoull(length.s.c_str(), nullptr, 10) : 0;
      if (entries < 1 || entries > kLongestFixed) return fail(p, "a list of a fixed length has 1 to " + std::to_string(kLongestFixed) + " entries: Fixed<f32, 16>");
      ++p;
      t.count = static_cast<u32>(entries);
      return expect(">");
    }
    return false;
  }
  /// Type name = value; ... }   ("{" has been read)
  /// `places`: what a node gives may be a place of the engine it binds - <node>_place<Type> result = {};
  /// (EngineFunction::place): per field the node's name before "_place", else empty.
  bool fields(std::vector<std::pair<std::string, TypeRef>>& out, std::vector<Value>* defaults, const std::string& what, std::vector<std::string>* places = nullptr) {
    while (!is("}")) {
      TypeRef t;
      std::string field;
      if (const Tok& w = peek(); places && w.kind == Tok::id && w.s.size() > 6 && w.s.ends_with("_place") && is("<", 1)) {
        p += 2;
        // (the type of the place: one the Blueprint knows - a struct or an enum of the engine is declared by the
        // library of the engine it uses, KERN_STRUCT(audio_BusSettings) {...} - else the reader says so)
        if (!type_here(t) && !failed())
          return fail(p, what + ": " + w.s + "<...> is the place of a node of the engine, of a type: " + kTypes + shown(peek()) +
                             (peek().kind == Tok::id ? " (a struct or an enum the engine's place is of is declared by the Blueprint or a library it uses)" : ""));
        if (failed() || !expect(">") || !word(field, "the name") || !expect("=") || !expect("{") || !expect("}") || !expect(";")) return false;
        out.push_back({field, t});
        places->resize(out.size());
        places->back() = w.s.substr(0, w.s.size() - 6);
        continue;
      }
      if (!type_here(t)) return fail(p, what + ": " + kTypes + shown(peek()));
      if (!word(field, "the name")) return false;
      Value v = zero_of(t, g);
      const std::size_t at = p;
      if (accept("=") && !typed_literal(t, v, field)) return false;
      if (!expect(";")) return false;
      if (!defaults && !(v == zero_of(t, g))) return fail(at, "what a node gives starts empty: " + field + " = " + literal(zero_of(t, g), t.of, g));
      out.push_back({field, t});
      if (places) places->resize(out.size());
      if (defaults) defaults->push_back(v);
    }
    return expect("}");
  }
  /// machine<id> = machine("name").state(...)...;   ("kern::Machine" has been read)
  bool machine_decl() {
    std::string var, what;
    const std::size_t at = p;
    if (!word(var, "machine<id>")) return false;
    const u32 id = numbered(var, "machine");
    if (!id) return fail(at, "a state machine is called machine<id> (machine3), not \"" + var + "\"");
    StateMachine m;
    m.id = id;
    if (!expect("=") || !expect("machine") || !expect("(") || !string(m.name, "the machine's name") || !expect(")")) return false;
    while (accept(".")) {
      const std::size_t call = p;
      if (!word(what, "state, on_event, after, when or automatic") || !expect("(")) return false;
      i64 a = 0;
      if (!integer(a, "the id")) return false;
      if (what == "state") {
        State st;
        st.id = static_cast<u32>(a);
        f64 x = 0, y = 0;
        if (!expect(",") || !string(st.name, "the state's name") || !expect(",") || !number(x, "x") || !expect(",") || !number(y, "y")) return false;
        st.x = static_cast<f32>(x);
        st.y = static_cast<f32>(y);
        if (accept(",")) {
          if (!expect("true", "(the initial state)")) return false;
          st.initial = true;
        }
        m.states.push_back(st);
      } else {
        Transition t;
        t.id = static_cast<u32>(a);
        i64 from = 0, to = 0;
        if (!expect(",") || !integer(from, "the state it leaves (0: any)") || !expect(",") || !integer(to, "the state it enters")) return false;
        t.from = static_cast<u32>(from);
        t.to = static_cast<u32>(to);
        if (what == "on_event") {
          t.trigger = TriggerKind::event;
          if (!expect(",") || !string(t.event, "the event's name")) return false;
        } else if (what == "after") {
          t.trigger = TriggerKind::timer;
          f64 seconds = 0;
          if (!expect(",") || !number(seconds, "the seconds")) return false;
          t.seconds = static_cast<f32>(seconds);
        } else if (what == "when") {
          t.trigger = TriggerKind::condition;
          if (!expect(",") || !string(t.variable, "the variable's name")) return false;
        } else if (what == "automatic") {
          t.trigger = TriggerKind::automatic;
        } else {
          return fail(call, "a state machine has state, on_event, after, when and automatic - not \"" + what + "\"");
        }
        if (accept(",") && !string(t.label, "the label")) return false;
        m.transitions.push_back(t);
      }
      if (!expect(")")) return false;
    }
    if (!expect(";")) return false;
    g.machines.push_back(std::move(m));
    return true;
  }
  /// kern::Node<id>
  bool node_base(bool& memory, u32& base_id) {
    i64 v = 0;
    if (!expect("kern") || !expect("::") || !expect("Node") || !expect("<") || !integer(v, "the node's id") || !expect(">")) return false;
    memory = true;
    base_id = static_cast<u32>(v);
    return true;
  }
  /// n<id>;   the name a member declaration ends with
  bool member_name(MemberDecl decl, u32 base_id) {
    std::string var;
    const std::size_t at = p;
    if (!word(var, "n<id>")) return false;
    const u32 id = numbered(var, "n");
    if (!id) return fail(at, "what a node gives or keeps is called n<id> (n12), not \"" + var + "\"");
    if (decl.memory && base_id != id) return fail(at, var + " keeps kern::Node<" + std::to_string(id) + ">, not kern::Node<" + std::to_string(base_id) + ">");
    if (members.count(id)) return fail(at, var + " is declared twice");
    decl.tok = at;
    members[id] = std::move(decl);
    return expect(";");
  }
  /// The settings of a node: <"a", "b"> (nothing when it has none). A setting that names a type
  /// is that type - <Float>, <List<Text>, "2"> - and is given by its name ("float"); `types`
  /// says which ones were written so.
  bool settings(std::vector<std::string>& out, std::vector<bool>* types = nullptr) {
    if (!accept("<")) return true;
    while (!is(">")) {
      std::string s;
      TypeRef t;
      if (accept("&")) {
        // &Weapon::Name   a struct and one of its fields: two settings in one
        // &Board::Before  a function of this Blueprint (its class): one setting, the function's name
        std::string owner, field;
        if (!word(owner, "a struct") || !expect("::") || !word(field, "a field of " + owner)) return false;
        if (owner == name) {
          out.push_back(std::move(field));
          if (types) types->push_back(false);
          if (!accept(",")) break;
          continue;
        }
        out.push_back(std::move(owner));
        out.push_back(std::move(field));
        if (types) { types->push_back(true); types->push_back(false); }
        if (!accept(",")) break;
        continue;
      }
      if (peek().kind == Tok::id && peek().s == "nullptr") {
        ++p;  // (a setting that names no function)
        out.emplace_back();
        if (types) types->push_back(false);
        if (!accept(",")) break;
        continue;
      }
      if (is("kern") && is("::", 1)) {
        // kern::App   a class of the engine (ParamDef::engine_class), by its C++ type
        if (!engine_class_here(s)) return false;
        out.push_back(std::move(s));
        if (types) types->push_back(true);
        if (!accept(",")) break;
        continue;
      }
      const bool is_type = peek().kind == Tok::id;
      if (is_type) {
        if (!type_here(t)) return fail(p, std::string("a setting is a text (\"...\") or a type - ") + kTypes + shown(peek()));
        s = type_text(t);
      } else if (!string(s, "a setting")) {
        return false;
      }
      out.push_back(std::move(s));
      if (types) types->push_back(is_type);
      if (!accept(",")) break;
    }
    return expect(">");
  }
  bool declarations() {
    std::string docs;
    bool has_docs = false, pure = false, external = false, has_event = false, overrides = false;
    std::size_t override_at = 0;
    std::string remote;  // (KERN_EXTERN_AS: the name the other Blueprint has the function under)
    std::string exported, wire;  // (KERN_EXPORT_AS: the C name the program gives the function under, and how its values cross)
    std::size_t export_at = 0;
    i64 job = -1;  // (KERN_JOB_AS: the kind of the engine's job the function is)
    std::size_t job_at = 0;
    Item event;
    auto take_docs = [&] {
      std::string r = has_docs ? docs : std::string();
      docs.clear();
      has_docs = false;
      return r;
    };
    while (!failed()) {
      const Tok t = peek();
      if (t.kind == Tok::doc) {
        docs += (has_docs ? "\n" : "") + t.s;
        has_docs = true;
        ++p;
        continue;
      }
      if (is("}")) break;
      if (t.kind == Tok::end) return fail(p, "\"};\" is missing at the end of the struct");
      const std::size_t at = p;
      if (is("KERN_ENUM") || is("KERN_PROJECT_ENUM")) {
        // KERN_ENUM(Mode, Closed, Opening, Open);   an enum of the Blueprint
        // KERN_PROJECT_ENUM(Mode, ...);             one of the project: the same in every Blueprint that has it
        EnumType e;
        e.project = is("KERN_PROJECT_ENUM");
        ++p;
        if (!expect("(") || !word(e.name, "the enum's name")) return false;
        if (g.enumeration(e.name) || g.structure(e.name) || g.variable(e.name) || g.function(e.name)) return fail(at + 2, "the name " + e.name + " is declared twice");
        while (accept(",")) {
          std::string value;
          const std::size_t where = p;
          if (!word(value, "a value's name")) return false;
          if (std::find(e.values.begin(), e.values.end(), value) != e.values.end()) return fail(where, e.name + " has the value " + value + " twice");
          e.values.push_back(std::move(value));
        }
        if (e.values.empty()) return fail(p, "an enum has values: KERN_ENUM(" + e.name + ", First, Second);");
        if (!expect(")") || !expect(";")) return false;
        e.help = take_docs();
        g.enums.push_back(std::move(e));
        continue;
      }
      if (is("KERN_STRUCT") || is("KERN_PROJECT_STRUCT")) {
        // KERN_STRUCT(Weapon) { Text Name = ""; Float Damage = 10.0; };   a struct of the Blueprint
        // KERN_PROJECT_STRUCT(Weapon) { ... };                            one of the project
        StructType s;
        s.project = is("KERN_PROJECT_STRUCT");
        ++p;
        if (!expect("(") || !word(s.name, "the struct's name")) return false;
        if (g.enumeration(s.name) || g.structure(s.name) || g.variable(s.name) || g.function(s.name)) return fail(at + 2, "the name " + s.name + " is declared twice");
        if (!expect(")") || !expect("{")) return false;
        while (!is("}")) {
          StructField f;
          // (a field is of a type declared above the struct: the struct itself is none of them)
          const Tok named = (is("List") || is("Fixed")) && is("<", 1) ? peek(2) : peek();
          if (named.kind == Tok::id && named.s == s.name) return fail(p, "the struct " + s.name + " cannot contain itself: a field is of a type declared above the struct");
          if (!type_here(f.type))
            return fail(p, "the struct " + s.name + ": " + shown(peek()) + " is no type here: a field is a number (bool, i8 ... u64, f32, f64), Vector, Text, Actor, an enum or a struct declared above this one, or a List of one of them");
          const std::size_t where = p;
          if (!word(f.name, "the field's name")) return false;
          if (s.field(f.name) >= 0) return fail(where, s.name + " has the field " + f.name + " twice");
          Value init = zero_of(f.type, g);
          if (accept("=") && !typed_literal(f.type, init, s.name + "." + f.name)) return false;
          if (!expect(";")) return false;
          f.value = init.to_json(g, f.type);
          s.fields.push_back(std::move(f));
        }
        if (s.fields.empty()) return fail(p, "a struct has fields: KERN_STRUCT(" + s.name + ") { f32 Field = 0.0f; };");
        if (s.fields.size() > StructType::kMaxFields) return fail(at + 2, s.name + " has " + std::to_string(s.fields.size()) + " fields: a struct has " + std::to_string(StructType::kMaxFields) + " at most");
        if (!expect("}") || !expect(";")) return false;
        s.help = take_docs();
        g.structs.push_back(std::move(s));
        continue;
      }
      // KERN_CONST Float Gravity = 9.81;   a constant: read like a variable, never changed
      const bool constant = accept("KERN_CONST");
      TypeRef type;
      if (constant && !type_here(type)) return fail(p, "KERN_CONST stands in front of a constant: KERN_CONST f32 Name = 1.0f;");
      if (constant || type_here(type)) {
        // a variable
        Variable v;
        v.constant = constant;
        v.type = type.type;
        v.of = type.of;
        v.count = type.count;
        if (!word(v.name, "the variable's name")) return false;
        Value init = zero_of(type, g);
        if (accept("=") && !typed_literal(type, init, v.name)) return false;
        if (!expect(";")) return false;
        if (g.variable(v.name)) return fail(at + 1, "the variable " + v.name + " is declared twice");
        v.value = init.to_json(g, type);
        v.help = take_docs();
        g.variables.push_back(std::move(v));
        continue;
      }
      if (is("kern") && is("::", 1) && is("Machine", 2)) {
        p += 3;
        take_docs();
        if (!machine_decl()) return false;
        continue;
      }
      if (is("kern") && is("::", 1) && is("Node", 2)) {
        MemberDecl d;
        u32 base = 0;
        take_docs();
        if (!node_base(d.memory, base) || !member_name(std::move(d), base)) return false;
        continue;
      }
      if (accept("struct")) {
        if (peek().kind == Tok::id) {
          // struct <Function>Result { ... };
          const std::string type_name = toks[p++].s;
          if (type_name.size() <= 6 || type_name.substr(type_name.size() - 6) != "Result")
            return fail(at + 1, "a struct with a name holds a function's results and is called <Function>Result");
          auto& r = results[type_name.substr(0, type_name.size() - 6)];
          if (!r.first.empty()) return fail(at + 1, type_name + " is declared twice");
          if (!expect("{") || !fields(r.first, &r.second, type_name) || !expect(";")) return false;
          if (r.first.empty()) return fail(at + 1, type_name + " is empty: a function without results is void");
          continue;
        }
        MemberDecl d;
        u32 base = 0;
        take_docs();
        if (accept(":") && !node_base(d.memory, base)) return false;
        if (!expect("{") || !fields(d.fields, nullptr, "what a node gives", &d.places) || !member_name(std::move(d), base)) return false;
        continue;
      }
      if (accept("KERN_EVENT")) {
        std::string handler;
        take_docs();
        event = Item();
        event.kind = Item::event;
        event.tok = at;
        if (!expect("(") || !word(handler, "on<id>")) return false;
        event.id = numbered(handler, "on");
        if (!event.id) return fail(at + 2, "an event's method is called on<id> (on5), not \"" + handler + "\"");
        if (!expect(",") || !word(event.fn, "the event") || !settings(event.params) || !expect(")")) return false;
        has_event = true;
        continue;
      }
      if (accept("auto")) {
        // auto n<id>() { return value; }
        std::string var;
        take_docs();
        Item it;
        it.kind = Item::shared;
        it.tok = p;
        if (!word(var, "n<id>")) return false;
        it.id = numbered(var, "n");
        if (!it.id) return fail(at + 1, "a value several bodies read is called n<id> (n12), not \"" + var + "\"");
        if (!expect("(") || !expect(")") || !expect("{")) return false;
        it.open = p;
        items.push_back(std::move(it));
        if (!skip_block()) return false;
        continue;
      }
      if (accept("KERN_PURE")) {
        pure = true;
        continue;
      }
      if (is("KERN_OVERRIDE")) {
        // KERN_OVERRIDE void update(...) { ... }   a function of the interface the Blueprint implements (Function::overrides)
        override_at = p++;
        overrides = true;
        const std::size_t q = is("KERN_PURE") ? 1 : 0;
        if (peek(q).kind != Tok::id || peek(q + 1).kind != Tok::id || !is("(", q + 2))
          return fail(override_at, "KERN_OVERRIDE stands in front of a function of the interface the Blueprint implements: KERN_OVERRIDE void update(...)");
        continue;
      }
      if (accept("KERN_EXPORT_AS")) {
        // KERN_EXPORT_AS("game_hud", "i32 text -> text") game_hudResult game_hud(...) { ... }   (Function::exported, Function::wire)
        export_at = p;
        if (!expect("(") || !string(exported, "the C name the program gives the function under") || !expect(",") ||
            !string(wire, "how its inputs and its output cross: \"i32 f32 text -> text\"") || !expect(")"))
          return false;
        if (exported.empty()) return fail(export_at, "KERN_EXPORT_AS names the export: KERN_EXPORT_AS(\"game_hud\", \"-> text\")");
        continue;
      }
      if (accept("KERN_JOB_AS")) {
        // KERN_JOB_AS(7) void run_tile(List<u8>& out, List<u8> in) { ... }   (Function::job)
        job_at = p;
        if (!expect("(") || !integer(job, "the kind of the engine's job the function is") || !expect(")")) return false;
        continue;
      }
      if (accept("KERN_EXTERN")) {
        external = true;
        continue;
      }
      if (accept("KERN_EXTERN_AS")) {
        // KERN_EXTERN_AS("Update") ZombiesUpdateResult Zombies_Update(...);   (the name the other Blueprint has it under)
        if (!expect("(") || !string(remote, "the name the other Blueprint has the function under") || !expect(")")) return false;
        if (remote.empty()) return fail(p, "KERN_EXTERN_AS names the function of the other Blueprint: KERN_EXTERN_AS(\"Update\")");
        external = true;
        continue;
      }
      if (t.kind != Tok::id) return fail(p, shown(t) + " is not part of a Blueprint");
      // void name(...) {   <Function>Result name(...) {   <Function>Result n<id>;
      std::string ret = toks[p++].s, fn;
      if (!word(fn, "a name")) return false;
      if (ret != "void" && numbered(fn, "n") && is(";")) {
        MemberDecl d;
        d.result = true;
        if (ret.size() <= 6 || ret.substr(ret.size() - 6) != "Result") return fail(at, "\"" + ret + "\" is no type here: what a called function gave is <Function>Result n<id>;");
        d.result_of = ret.substr(0, ret.size() - 6);
        --p;
        take_docs();
        if (!member_name(std::move(d), 0)) return false;
        continue;
      }
      if (ret != "void" && (ret.size() <= 6 || ret.substr(ret.size() - 6) != "Result"))
        return fail(at, "\"" + ret + "\" is no type here: a variable is a number (bool, i8 ... u64, f32, f64), Vector, Text, Actor, an enum or a struct declared above it, or a List of one of them; a function gives void or <Function>Result");
      if (!expect("(")) return false;
      Item it;
      if (ret == "void" && numbered(fn, "on")) {
        if (!has_event || event.id != numbered(fn, "on")) return fail(at + 1, fn + " needs its KERN_EVENT(" + fn + ", <event>) on the line above");
        it = event;
        has_event = false;
        while (!is(")")) {
          TypeRef pt;
          std::string arg;
          if (!type_here(pt)) return fail(p, kTypes + shown(peek()));
          if (!word(arg, "the parameter's name")) return false;
          it.args.push_back({arg, pt});
          if (!accept(",")) break;
        }
        take_docs();
      } else if (ret == "void" && numbered(fn, "go")) {
        it.kind = Item::go;
        it.id = numbered(fn, "go");
        if (accept("Text")) {
          if (!expect("entry", "(the exec input the step is entered through)")) return false;
          it.entry = true;
        }
        take_docs();
      } else if (ret == "void" && fn == "detached") {
        it.kind = Item::loose;
        take_docs();
      } else {
        // a function
        Function f;
        f.name = fn;
        f.pure = pure;
        f.overrides = overrides;
        f.external = external;
        f.remote = std::move(remote);
        remote.clear();
        if (pure && external) return fail(at, "a function of another Blueprint is called as a step: KERN_EXTERN, not KERN_PURE");
        if (g.function(fn)) return fail(at + 1, "the function " + fn + " is declared twice");
        if (ret != "void") {
          if (ret != fn + "Result") return fail(at, "the function " + fn + " gives " + fn + "Result (or is void), not \"" + ret + "\"");
          auto r = results.find(fn);
          if (r == results.end()) return fail(at, "struct " + ret + " { ... }; must be declared above the function");
          for (std::size_t k = 0; k < r->second.first.size(); ++k)
            f.outputs.push_back({r->second.first[k].first, r->second.first[k].second.type, r->second.second[k].to_json(g, r->second.first[k].second), r->second.first[k].second.of,
                                 r->second.first[k].second.count});
        }
        while (!is(")")) {
          FunctionPin in;
          TypeRef in_type;
          in.constant = accept("const");
          if (!type_here(in_type)) return fail(p, kTypes + shown(peek()));
          in.type = in_type.type;
          in.of = in_type.of;
          in.count = in_type.count;
          in.ref = accept("&");
          if (in.constant && !in.ref) return fail(p, "a const input is a reference: const " + cpp_type(in_type) + "& name (an input by value is " + cpp_type(in_type) + " name = value)");
          if (!word(in.name, "the input's name")) return false;
          Value v = zero_of(in_type, g);
          if (in.ref && is("=")) return fail(p, in.name + " is a reference: the call names its place, it has no default");
          if (accept("=") && !typed_literal(in_type, v, in.name)) return false;
          in.value = v.to_json(g, in_type);
          f.inputs.push_back(std::move(in));
          if (!accept(",")) break;
        }
        f.help = take_docs();
        f.exported = std::move(exported);
        f.wire = std::move(wire);
        exported.clear();
        wire.clear();
        if (std::string why; !export_ok(f, &why)) return fail(export_at ? export_at : at, why);
        export_at = 0;
        f.job = job < 0 || job > 0x7fffffff ? (job < 0 ? -1 : 0x7fffffff) : static_cast<i32>(job);
        job = -1;
        if (std::string why; !job_ok(f, &why)) return fail(job_at ? job_at : at, why);
        job_at = 0;
        it.kind = Item::function;
        it.fn = fn;
        g.functions.push_back(std::move(f));
      }
      it.tok = at + 1;
      if (external && it.kind != Item::function) return fail(at, "KERN_EXTERN stands in front of a function of another Blueprint");
      if (!exported.empty()) return fail(export_at, "KERN_EXPORT_AS stands in front of a function");
      if (job >= 0) return fail(job_at, "KERN_JOB_AS stands in front of a function");
      if (overrides && it.kind != Item::function) return fail(override_at, "KERN_OVERRIDE stands in front of a function of the interface the Blueprint implements");
      pure = false;
      overrides = false;
      if (!expect(")")) return false;
      if (external) {
        // KERN_EXTERN FnResult Fn(...);   what a function of another Blueprint looks like: no body
        external = false;
        if (!expect(";", "(a function of another Blueprint has no body here)")) return false;
        continue;
      }
      if (!expect("{")) return false;
      if (it.kind == Item::function) {
        // Type Name = value;   its local variables, at the top of its body
        Function& f = g.functions.back();
        for (TypeRef type; (((is("List") || is("Fixed") || is("Map") || is("Set") || is("Callback") || is("Object")) && is("<", 1)) || (peek(1).kind == Tok::id && !numbered(peek(1).s, "n") && (is("=", 2) || is(";", 2)))) && type_here(type);) {
          FunctionPin l;
          l.type = type.type;
          l.of = type.of;
          l.count = type.count;
          const std::size_t where = p;
          if (!word(l.name, "the local variable's name")) return false;
          if (f.local(l.name)) return fail(where, "the function " + f.name + " has the local variable " + l.name + " twice");
          if (g.variable(l.name) || g.function(l.name) || f.input(l.name) || f.output(l.name))
            return fail(where, "the local variable " + l.name + " of " + f.name + " has the name of a variable, a function or one of its pins");
          Value init = zero_of(type, g);
          if (accept("=") && !typed_literal(type, init, l.name)) return false;
          if (!expect(";")) return false;
          l.value = init.to_json(g, type);
          f.locals.push_back(std::move(l));
        }
        if (failed()) return false;
        // FnResult n12;   struct { Float value = 0.0; } n13;   struct : kern::Node<14> { Int index = 0; } n14;
        // what its steps give and its loops keep, the call's own (Writer::body)
        for (;;) {
          MemberDecl d;
          d.local = f.name;
          u32 base = 0;
          if (peek().kind == Tok::id && peek(1).kind == Tok::id && numbered(peek(1).s, "n") && is(";", 2)) {
            const std::size_t at_type = p;
            const std::string ret = toks[p++].s;
            if (ret.size() <= 6 || ret.substr(ret.size() - 6) != "Result") return fail(at_type, "\"" + ret + "\" is no type here: what a called function gave is <Function>Result n<id>;");
            d.result = true;
            d.result_of = ret.substr(0, ret.size() - 6);
            if (!member_name(std::move(d), 0)) return false;
            continue;
          }
          if (is("kern") && is("::", 1) && is("Node", 2)) {
            if (!node_base(d.memory, base) || !member_name(std::move(d), base)) return false;
            continue;
          }
          if (!(is("struct") && (is("{", 1) || is(":", 1)))) break;
          ++p;
          if (accept(":") && !node_base(d.memory, base)) return false;
          // (a place of the engine the node binds - engine_mixer_bus_place<audio_BusSettings> result = {}; - as among the members)
          if (!expect("{") || !fields(d.fields, nullptr, "what a node gives", &d.places) || !member_name(std::move(d), base)) return false;
        }
      }
      it.open = p;
      items.push_back(std::move(it));
      if (!skip_block()) return false;
    }
    if (failed()) return false;
    if (has_event) return fail(event.tok, "KERN_EVENT(on" + std::to_string(event.id) + ", ...) needs its method void on" + std::to_string(event.id) + "(...) on the next line");
    for (const auto& [fn, r] : results)
      if (!g.function(fn)) return fail(p, "struct " + fn + "Result has no function " + fn);
    return true;
  }

  // ---- nodes ----
  /// The variable a name means here: in a function's own body one of its local variables,
  /// everywhere a variable of the Blueprint.
  /// What a name is where the text stands: a local variable or an input of the function whose
  /// body it is, or a variable of the Blueprint (Graph::Root).
  /// `name` is "n<id>.<output>" of a node already read that binds a place of the engine (EngineFunction::place):
  /// its id, and in `out` the place (Graph::root_of, Root::bound). 0: it is none.
  u32 bound_named(const std::string& name, Variable* out = nullptr) const {
    const std::size_t dot = name.find('.');
    const u32 id = dot == std::string::npos ? 0 : numbered(name.substr(0, dot), "n");
    auto it = id ? declared.find(id) : declared.end();
    if (it == declared.end()) return 0;
    const EngineFunction* f = engine_function(made[static_cast<std::size_t>(it->second)].def->type);
    if (!f || !f->place || name.substr(dot + 1) != f->outputs[0].id) return 0;
    if (out) *out = Variable{name, f->outputs[0].type, {}, {}, f->outputs[0].of ? f->outputs[0].of : ""};
    return id;
  }
  /// The same where the text stands: n<id> . <output> (then `name` is that).
  u32 bound_ahead(std::string& name, std::size_t q = 0) const {
    if (peek(q).kind != Tok::id || !is(".", q + 1) || peek(q + 2).kind != Tok::id) return 0;
    name = peek(q).s + "." + peek(q + 2).s;
    return bound_named(name);
  }
  Graph::Root root_here(const std::string& name, Variable& out) const {
    if (bound_named(name, &out)) return Graph::Root::bound;
    if (const FunctionPin* l = scope.function ? scope.function->local(name) : nullptr) {
      // (a const reference: read where it is named, never changed - as a const reference input is)
      if (l->ref && std::find(refs_open.begin(), refs_open.end(), name) == refs_open.end()) return Graph::Root::none;
      out = Variable{l->name, l->type, l->value, {}, l->of, l->count};
      return l->ref ? Graph::Root::constant_reference : Graph::Root::local;
    }
    if (const FunctionPin* in = scope.function ? scope.function->input(name) : nullptr) {
      out = Variable{in->name, in->type, in->value, {}, in->of, in->count};
      return !in->ref ? Graph::Root::input : in->constant ? Graph::Root::constant_reference : Graph::Root::reference;
    }
    const Variable* v = g.variable(name);
    if (v) out = *v;
    return !v ? Graph::Root::none : v->constant ? Graph::Root::constant : Graph::Root::variable;
  }
  /// Is `name` read and set like a variable here: a variable, a local variable, a reference
  /// input of the function? (An input by value is the function's own value: its parameter.)
  bool variable_here(const std::string& name, Variable& out) const {
    const Graph::Root root = root_here(name, out);
    return root != Graph::Root::none && root != Graph::Root::input;
  }
  /// The settings of a node that names it (a local variable or an input: with its function as "scope").
  std::vector<std::pair<std::string, std::string>> naming(const std::string& variable) const {
    if (const u32 id = bound_named(variable)) return {{"bound", std::to_string(id)}};
    std::vector<std::pair<std::string, std::string>> r{{"variable", variable}};
    if (scope.function && (scope.function->local(variable) || scope.function->input(variable))) r.push_back({"scope", scope.function->name});
    return r;
  }
  int make(const NodeDef* def, std::size_t tok, std::vector<std::pair<std::string, std::string>> params = {}) {
    Made m;
    m.def = def;
    m.node.type = def->type;
    m.node.params = std::move(params);
    m.tok = tok;
    m.pure = def->kind == NodeKind::pure;
    m.body = scope.body;
    if (!m.pure && def->kind != NodeKind::event) { ++scope.column; scope.row = 0; }
    m.column = scope.column;
    m.row = m.pure ? ++scope.row : 0;
    // (a node that names a place of the engine has the pins of what the node that binds it gives: that node is
    // read, not yet in the graph - it stands there while the pins are made)
    bool lent = false;
    if (const std::string b = m.node.param("bound"); !b.empty()) {
      const u32 id = numbered("n" + b, "n");
      if (auto it = id ? declared.find(id) : declared.end(); it != declared.end() && !g.find(id)) {
        Node e = made[static_cast<std::size_t>(it->second)].node;
        e.id = id;
        g.nodes.push_back(std::move(e));
        lent = true;
      }
    }
    lib.pins(m.node, g, m.in, m.out);
    if (lent) g.nodes.pop_back();
    made.push_back(std::move(m));
    return static_cast<int>(made.size()) - 1;
  }
  int make(const char* type, std::size_t tok, std::vector<std::pair<std::string, std::string>> params = {}) {
    const NodeDef* def = lib.find(type);
    if (!def) { fail(tok, std::string("this library has no ") + type); return -1; }
    return make(def, tok, std::move(params));
  }
  static std::string settings_text(const NodeDef* def) {
    std::string want;
    std::size_t count = 0;
    for (std::size_t k = 0; k < def->params.size(); ++k) {
      const ParamDef& pd = def->params[k];
      if (pd.kind == ParamDef::Kind::variable || pd.kind == ParamDef::Kind::scope || pd.kind == ParamDef::Kind::path) continue;
      if (pd.kind == ParamDef::Kind::type && pd.structs_only && k + 1 < def->params.size() && def->params[k + 1].kind == ParamDef::Kind::field) {
        want += (want.empty() ? "" : ", ") + std::string("&AStruct::Field");
        ++count;
        ++k;
        continue;
      }
      PinType type = kFloat;
      want += (want.empty() ? "" : ", ") +
              (pd.kind == ParamDef::Kind::type ? (pd.enums_only ? std::string("AnEnum") : pd.structs_only ? std::string("AStruct") : pin_type_from_name(pd.def, type) ? std::string(cpp_type(type)) : std::string("Type"))
                                               : "\"" + pd.def + "\"");
      ++count;
    }
    return count == 0 ? " has no settings (no <...>)" : " has " + std::to_string(count) + " setting(s): " + node_name(def->type) + "<" + want + ">";
  }
  /// A node made from its function's name and settings (the name has been read). A setting that
  /// names a variable is the call's first value, the variable itself - after the member n<id>
  /// and the exec input: list_add(n7, Scores, 1.0). It is read ahead here (the node's pins
  /// depend on it) and taken in its place (variable_args).
  int make_named(const NodeDef* def, std::size_t tok) {
    std::vector<std::string> given;
    std::vector<bool> as_type;
    if (!settings(given, &as_type)) return -1;
    std::size_t written = 0, variables = 0;
    for (const ParamDef& pd : def->params)
      if (pd.kind != ParamDef::Kind::scope && pd.kind != ParamDef::Kind::path) ++(pd.kind == ParamDef::Kind::variable ? variables : written);
    if (given.size() != written) { fail(tok, node_name(def->type) + settings_text(def)); return -1; }
    // (a type is written as a type, everything else as a text; and the type is one the setting can name)
    for (std::size_t k = 0, at = 0; k < def->params.size(); ++k) {
      const ParamDef& pd = def->params[k];
      if (pd.kind == ParamDef::Kind::variable || pd.kind == ParamDef::Kind::scope || pd.kind == ParamDef::Kind::path) continue;
      bool fits = as_type[at] == (pd.kind == ParamDef::Kind::type || pd.engine_class);
      if (fits && pd.engine_class && pd.key == "interface" && !engine_interface(given[at])) {
        fail(tok, node_name(def->type) + ": the engine has no interface " + engine_class_cpp(given[at]) + " (" + interface_names() + ")");
        return -1;
      }
      if (fits && pd.engine_class && pd.key != "interface" && !engine_class(given[at])) {   // (any class of the engine: object_valid<kern::audio::Mixer>)
        fail(tok, node_name(def->type) + ": the engine has no class " + engine_class_cpp(given[at]) + " (one with objects in a Blueprint: kern/docs/engine_object.md)");
        return -1;
      }
      if (fits && pd.kind == ParamDef::Kind::type) {
        fits = false;
        for (const TypeRef& choice : type_choices(pd, g)) fits = fits || given[at] == type_text(choice);
      }
      if (!fits) { fail(tok, node_name(def->type) + settings_text(def)); return -1; }
      ++at;
    }
    std::vector<std::string> names;
    std::string path;  // (of a node that names a place: what follows its variable)
    if (variables) {
      const std::string fname = node_name(def->type);
      if (!is("(")) { fail(p, fname + "(...) expected, not " + shown(peek())); return -1; }
      std::size_t q = 1;
      if (peek(q).kind == Tok::id && numbered(peek(q).s, "n") && is(",", q + 1)) q += 2;                        // (its member)
      if ((peek(q).kind == Tok::text || (peek(q).kind == Tok::id && peek(q).s == "entry")) && is(",", q + 1)) q += 2;  // (its exec input)
      if (is("*", q) && peek(q + 1).kind == Tok::id && peek(q + 1).s == "this" && is(",", q + 2)) q += 3;          // (the object its function runs on: runs_function)
      for (std::size_t k = 0; k < variables; ++k, q += 2) {
        Variable named;
        if (std::string var; names_place(*def) && bound_ahead(var, q)) {
          // (a place of the engine: n12.result and what follows it)
          names.push_back(var);
          const std::size_t name = q + 2;
          q += 3;
          if (!path_ahead(q, path) || !place_fits(var, path, p + name, false)) return -1;
          --q;
          continue;
        }
        if (peek(q).kind != Tok::id || !variable_here(peek(q).s, named)) {
          fail(p + q, fname + " changes a variable: that variable is its first value - " + fname + "(Variable, ...) - not " + shown(peek(q)));
          return -1;
        }
        names.push_back(peek(q).s);
        if (names_place(*def)) {
          // (the place it changes: the variable and what follows it, up to the comma)
          const std::size_t name = q;
          ++q;
          if (!path_ahead(q, path) || !place_fits(names.back(), path, p + name, false)) return -1;
          --q;
        }
      }
    }
    std::vector<std::pair<std::string, std::string>> params;
    std::size_t g_at = 0, v_at = 0;
    for (const ParamDef& pd : def->params) {
      if (pd.kind == ParamDef::Kind::path) {
        if (!path.empty()) params.push_back({pd.key, path});
      } else if (pd.kind != ParamDef::Kind::scope) {
        if (pd.kind == ParamDef::Kind::variable && bound_named(names[v_at])) params.push_back({"bound", std::to_string(bound_named(names[v_at++]))});
        else params.push_back({pd.key, pd.kind == ParamDef::Kind::variable ? names[v_at++] : given[g_at++]});
      } else if (scope.function && !names.empty() && (scope.function->local(names.front()) || scope.function->input(names.front()))) {
        params.push_back({pd.key, scope.function->name});
      }
    }
    return make(def, tok, std::move(params));
  }
  /// The path of a place, read ahead: `q` stands behind the variable's name (so many tokens
  /// ahead) and is moved behind what follows it - .Field and [index] -, `path` is that as a
  /// node's setting has it (".Wheels[].Slip"). The indices are not read here: the node they belong
  /// to has to be made first (place_rest reads them).
  bool path_ahead(std::size_t& q, std::string& path) {
    path.clear();
    for (;;) {
      if (is(".", q) && peek(q + 1).kind == Tok::id) {
        path += "." + peek(q + 1).s;
        q += 2;
        continue;
      }
      if (!is("[", q)) return true;
      int depth = 0;
      std::size_t end = q;
      for (;; ++end) {
        if (peek(end).kind == Tok::end) return fail(p + q, "\"[\" is not closed: a list's entry is List[index]");
        if (peek(end).kind != Tok::punct) continue;
        if (is("[", end) || is("(", end) || is("{", end)) ++depth;
        else if ((is("]", end) || is(")", end) || is("}", end)) && --depth == 0) break;
      }
      path += "[]";
      q = end + 1;
    }
  }
  /// Does `path` lead from the variable `var` to a place? `tok`: where the variable's name stands.
  /// `set`: the place is about to be changed field by field (the words of the refusal).
  bool place_fits(const std::string& var, const std::string& path, std::size_t tok, bool set, TypeRef* type = nullptr) {
    Variable named;
    const Graph::Root root = root_here(var, named);
    if (root == Graph::Root::none) return fail(tok, "\"" + var + "\" is no variable");
    if (set && root == Graph::Root::constant) return fail(tok, var + " is a constant: it is read, not changed");
    if (set && root == Graph::Root::constant_reference && scope.function && scope.function->local(var))
      return fail(tok, var + " is a const reference: it names what it was given where it is declared, nothing changes that here");
    if (set && !Graph::writable(root))
      return fail(tok, var + " is " + (root == Graph::Root::input ? "an input by value" : "a const reference") + ": it is read, not changed (an input that is changed where the caller has it: " +
                           cpp_type(TypeRef{named.type, named.of}) + "& " + var + ")");
    TypeRef at{named.type, named.of};
    std::string name = var;
    std::vector<std::string> steps;
    path_steps(path, steps);
    std::size_t where = tok + 1;  // (the token of the step)
    for (const std::string& step : steps) {
      if (step.empty()) {
        if (!is_list(at.type) && at.type != PinType::map) return fail(where, name + " is " + cpp_type(at) + ": it has no entries");
        at = at.type == PinType::map ? value_type(at) : TypeRef{element_of(at.type), at.of};  // (of a map: the value at its place)
        name += "[]";
        int depth = 0;
        for (;; ++where) {
          const Tok& t = toks[std::min(where, toks.size() - 1)];
          if (t.kind == Tok::end) break;
          if (t.kind != Tok::punct) continue;
          if (t.s == "[" || t.s == "(" || t.s == "{") ++depth;
          else if ((t.s == "]" || t.s == ")" || t.s == "}") && --depth == 0) break;
        }
        ++where;
        continue;
      }
      const StructType* s = at.type == PinType::structure ? g.structure(at.of) : nullptr;
      if (!s) return fail(where, name + " is " + cpp_type(at) + (set ? ": only a struct has fields to set (Variable.Field = value;)" : ": it has no fields"));
      const int k = s->field(step);
      if (k < 0) return fail(where + 1, s->name + " has no field \"" + step + "\" (" + field_names(*s) + ")");
      at = s->fields[static_cast<std::size_t>(k)].type;
      name += "." + step;
      where += 2;
    }
    if (type) *type = at;
    return true;
  }
  /// What follows the variable's name in a place - .Field and [index] - for the node that names
  /// the place (path_ahead has read its shape): every index is the node's next index input.
  bool place_rest(int node, const std::string& prefix = {}) {
    for (std::size_t entry = 0;;) {
      if (is(".") && peek(1).kind == Tok::id) {
        p += 2;
        continue;
      }
      if (!is("[")) return true;
      ++p;
      const Src s = value();
      if (failed()) return false;
      int pin = -1;
      const Made& m = made[static_cast<std::size_t>(node)];
      for (std::size_t k = 0; k < m.in.size(); ++k)
        if (m.in[k].id == prefix + path_pin(entry)) pin = static_cast<int>(k);
      if (pin < 0) return fail(p, "this place has no entry here");
      if (!bind(node, pin, s) || !expect("]", "(a list's entry is List[index])")) return false;
      ++entry;
    }
  }
  bool declare(u32 id, int node, std::size_t tok) {
    if (id == 0 || node < 0) return !failed();
    Made& m = made[static_cast<std::size_t>(node)];
    if (m.declared && m.declared != id) return fail(tok, "this node is n" + std::to_string(m.declared) + " and n" + std::to_string(id) + " at once");
    auto it = declared.find(id);
    if (it != declared.end() && it->second != node) return fail(tok, "the number " + std::to_string(id) + " names two nodes");
    m.declared = id;
    declared[id] = node;
    return true;
  }
  std::vector<int> data_inputs(int node) const {
    std::vector<int> r;
    const Made& m = made[static_cast<std::size_t>(node)];
    const bool place = names_place(*m.def);  // (the indices of its path stand in the place, not among its values)
    const bool call = m.def->type == "func.call" || m.def->type == "func.pure" || m.def->type == "func.callback";  // (so do those of the places a call names: "<input>.path0")
    for (std::size_t k = 0; k < m.in.size(); ++k)
      if (m.in[k].type != PinType::exec && !(place && is_path_pin(m.in[k].id)) && !(call && m.in[k].id.find('.') != std::string::npos)) r.push_back(static_cast<int>(k));
    return r;
  }
  std::vector<std::string> exec_pins(int node, bool inputs) const {
    std::vector<std::string> r;
    const Made& m = made[static_cast<std::size_t>(node)];
    for (const PinDef& pd : inputs ? m.in : m.out) if (pd.type == PinType::exec) r.push_back(pd.id);
    return r;
  }
  /// The exec output `k` of a node the notation has its own words for (if, while, =, a call).
  End out(int node, std::size_t k) const {
    const std::vector<std::string> outs = exec_pins(node, false);
    return {node, k < outs.size() ? outs[k] : std::string("?")};
  }
  /// Gives input `k` of `node` what `src` is.
  bool bind(int node, int k, const Src& src) {
    Made& m = made[static_cast<std::size_t>(node)];
    const PinDef pin = m.in[static_cast<std::size_t>(k)];
    if (!src.literal) {
      data_wires.push_back({node, pin.id, src});
      return true;
    }
    const TypeRef want{pin.type, pin.of};
    if (src.cast) return fail(src.tok, "a value written out needs no kern::to: write the " + cpp_type(want) + " itself");
    Value v = src.value;
    if (src.of.empty() && !literal_for(pin.type, v, src.tok, "\"" + pin.id + "\" of " + node_name(m.def->type))) return false;
    // (a list of a fixed length says its length: the input's - Fixed<fc_PT1, 3>{...} for a field of three)
    if (src.count && !pin.count)
      return fail(src.tok, "a list of a fixed length is what a place is declared as - a value written out is " + cpp_type(TypeRef{v.type, src.of}) + "{...}");
    if (src.count && src.count != pin.count)
      return fail(src.tok, "\"" + pin.id + "\" of " + node_name(m.def->type) + " is " + cpp_type(TypeRef{pin.type, pin.of, pin.count}) + ", this is " +
                               cpp_type(TypeRef{v.type, src.of, src.count}));
    // (an input of a list of whole numbers of any type: a list written out is of its own type - kAnyWidth)
    const bool any_list = pin.of == kAnyWidth && is_list(v.type) && is_integer(element_of(v.type)) && src.of.empty();
    if ((v.type != pin.type && !any_list) || (src.of != pin.of && !any_list))
      return fail(src.tok, "\"" + pin.id + "\" of " + node_name(m.def->type) + " is " + cpp_type(want) + ", this is " + cpp_type(TypeRef{v.type, src.of}) + " (a " + cpp_type(want) + " looks like " +
                               literal(zero_of(want, g), pin.of, g) + ")");
    m.node.set_value(pin.id, v.to_json(g, TypeRef{pin.type, any_list ? std::string() : pin.of}));
    return true;
  }
  /// Wires the exec outputs `from` to the exec input `in` of `node` ("": its first), or of the step go<id>.
  void enter(const Ends& from, int node, const std::string& in, std::size_t tok, u32 id = 0) {
    for (const End& e : from) if (e.node >= 0) exec_wires.push_back({e.node, e.out, node, id, in, tok});
  }

  // ---- values ----
  struct Args {
    Reader& r;
    bool first = true;
    /// Is there another argument? (reads the comma in front of it)
    bool more() {
      if (r.is(")")) return false;
      if (!first && !r.accept(",")) return false;
      first = false;
      return true;
    }
  };
  std::string takes(int node, const std::string& what) const {
    const Made& m = made[static_cast<std::size_t>(node)];
    std::string list;
    for (int j : data_inputs(node)) list += (list.empty() ? "" : ", ") + m.in[static_cast<std::size_t>(j)].id;
    return what + " takes " + std::to_string(data_inputs(node).size()) + " value(s)" + (list.empty() ? std::string() : ": " + list);
  }
  bool args_of(int node, Args& a, const std::string& what) {
    for (int k : data_inputs(node)) {
      if (!a.more()) return fail(p, takes(node, what));
      const Src s = value();
      if (failed() || !bind(node, k, s)) return false;
    }
    return true;
  }
  /// The member n<id> a node's call starts with (when the next argument is one).
  bool member_arg(int node, Args& a) {
    if (peek().kind != Tok::id || !numbered(peek().s, "n") || !(is(",", 1) || is(")", 1))) return true;
    a.more();
    if (!declare(numbered(peek().s, "n"), node, p)) return false;
    ++p;
    return true;
  }
  /// The variables a node's settings name, where its call has them: its first values (make_named
  /// has read them ahead).
  bool variable_args(int node, Args& a) {
    const Made& m = made[static_cast<std::size_t>(node)];
    for (const ParamDef& pd : m.def->params) {
      if (pd.kind != ParamDef::Kind::variable) continue;
      const std::string name = m.node.param(pd.key);
      if (const std::string bound = m.node.param("bound"); name.empty() && !bound.empty()) {
        // (a place of the engine: n12.result and what follows it)
        std::string var;
        if (!a.more() || std::to_string(bound_ahead(var)) != bound) return fail(p, node_name(m.def->type) + ": the place n" + bound + " bound expected, not " + shown(peek()));
        p += 3;
        if (!place_rest(node)) return false;
        continue;
      }
      if (!a.more() || peek().kind != Tok::id || peek().s != name) return fail(p, node_name(m.def->type) + ": the variable " + name + " expected, not " + shown(peek()));
      ++p;
      if (names_place(*m.def) && !place_rest(node)) return false;
    }
    return true;
  }
  /// A value node called by its function's name: math_add(a, b), math_random(n7, 0.0, 1.0).
  Src pure_call(const NodeDef* def, std::size_t tok) {
    Src s;
    s.tok = tok;
    const int node = make_named(def, tok);
    if (node < 0 || !expect("(")) return s;
    Args a{*this};
    if (!member_arg(node, a) || !variable_args(node, a) || !args_of(node, a, node_name(def->type))) return s;
    if (!is(")")) { fail(p, takes(node, node_name(def->type)) + " - \")\" expected, not " + shown(peek())); return s; }
    ++p;
    s.node = node;
    s.root = true;
    return s;
  }
  Src value() {
    Src s;
    s.tok = p;
    if (failed()) return s;
    Value v;
    if (literal_here(v, &s.of, &s.count)) {
      s.literal = true;
      s.value = v;
      return s;
    }
    const Tok t = peek();
    if (t.kind != Tok::id) { fail(p, "a value expected, not " + shown(t)); return s; }
    if (t.s == "std") {
      // std::move(value): the value, handed over - what the wire carries is the same (the text
      // says it where a value is not needed again; the graph has nothing to say for it)
      const std::size_t at = p;
      p += 1;
      if (!expect("::") || !expect("move") || !expect("(")) return s;
      Src handed = value();
      if (!failed()) expect(")");
      handed.moved = at + 1;
      handed.root = false;
      moves.push_back(at);
      return handed;
    }
    if (t.s == "kern") {
      p += 1;
      if (!expect("::")) return s;
      if (accept("read")) {
        // kern::read(Cars)[i].Speed: the place read as it stands (Get) - a variable, a local variable, an input
        if (!expect("(")) return s;
        const Tok v = peek();
        if (v.kind != Tok::id) { fail(p, "kern::read(variable): a variable expected, not " + shown(v)); return s; }
        Variable named;
        const Graph::Root root = root_here(v.s, named);
        if (root == Graph::Root::none || root == Graph::Root::bound) { fail(p, "kern::read(" + v.s + "): \"" + v.s + "\" is no variable"); return s; }
        const std::size_t name_at = p;
        ++p;
        if (!expect(")")) return s;
        std::size_t q = 0;
        std::string path;
        if (!path_ahead(q, path) || !place_fits(v.s, path, name_at, false)) return s;
        if (path.find("[]") == std::string::npos) { fail(name_at, "kern::read(" + v.s + ") reads a place through an entry of a list: kern::read(" + v.s + ")[i]"); return s; }
        std::vector<std::pair<std::string, std::string>> params = naming(v.s);
        params.push_back({"path", path});
        const int node = make("var.get", s.tok, std::move(params));
        if (node < 0 || !place_rest(node)) return s;
        s.node = node;
        s.root = true;
        return s;
      }
      if (accept("to")) {
        TypeRef to;
        if (!expect("<")) return s;
        if (!type_here(to)) { fail(p, "kern::to<Type>: a type expected, not " + shown(peek())); return s; }
        if (is_number(to.type)) { fail(p - 1, "no wire converts a number: a conversion is a node - num_cast<To, From>(x)"); return s; }
        // (no wire converts any value: a text of a number is num_text<T>(x), of a list list_text<T>(l))
        fail(p - 1, "no wire converts: a conversion is a node - num_text<T>(x), list_text<T>(list), num_cast<To, From>(x)");
        return s;
        if (!expect(">") || !expect("(")) return s;
        Src inner = value();
        if (failed() || !expect(")")) return s;
        if (inner.cast) { fail(s.tok, "one kern::to is enough"); return s; }
        inner.cast = true;
        inner.to = to.type;
        inner.tok = s.tok;
        inner.root = false;
        return inner;
      }
      if (accept("formula")) return formula(s.tok);
      fail(p, "kern::to<Type>(value) or kern::formula(...) expected, not kern::" + (peek().kind == Tok::id ? peek().s : shown(peek())));
      return s;
    }
    if (std::string var; bound_ahead(var)) {
      // (a place of the engine, read where it stands: n12.result[i].to)
      p += 3;
      std::size_t q = 0;
      std::string path;
      if (!path_ahead(q, path) || !place_fits(var, path, p - 1, false)) return s;
      std::vector<std::pair<std::string, std::string>> params = naming(var);
      if (!path.empty()) params.push_back({"path", path});
      const int node = make("var.get", s.tok, std::move(params));
      if (node < 0 || !place_rest(node)) return s;
      s.node = node;
      s.root = true;
      return s;
    }
    if (const u32 id = numbered(t.s, "n")) {
      ++p;
      s.id = id;
      if (accept("(")) {
        if (!expect(")")) return s;
        s.call = true;
      } else if (!is(".")) {
        fail(s.tok, t.s + " alone is no value: " + t.s + ".<output> reads what the node gave, " + t.s + "() a value with that name");
        return s;
      }
      if (accept(".") && !word(s.pin, "the output's name")) return s;
      return s;
    }
    ++p;
    if (scope.root >= 0) {
      const Made& root = made[static_cast<std::size_t>(scope.root)];
      for (const PinDef& pd : root.out)
        if (pd.type != PinType::exec && pd.id == t.s) {
          if ((is(".") || is("[")) && scope.function && scope.function->input(t.s)) {
            // a place in an input by value, read where it stands: car.Wheels[i].Slip
            std::size_t q = 0;
            std::string path;
            if (!path_ahead(q, path) || !place_fits(t.s, path, p - 1, false)) return s;
            std::vector<std::pair<std::string, std::string>> params = naming(t.s);
            params.push_back({"path", path});
            const int node = make("var.get", s.tok, std::move(params));
            if (node < 0 || !place_rest(node)) return s;
            s.node = node;
            s.root = true;
            return s;
          }
          s.node = scope.root;
          s.pin = pd.id;
          return s;
        }
    }
    if (t.s == "callback" && is("<")) {
      // callback<&Lib::fn>(place): Make Callback - a function of a library the engine calls; the place binds its
      // first input where that is a const reference
      p += 1;
      std::string owner, fn, more;
      if (!expect("&", "(callback<&Library::function>(place))") || !word(owner, "a library")) return s;
      if (const std::size_t at = owner.find("::"); at != std::string::npos) {  // (a name with its library, read as one: Ground::height)
        fn = owner.substr(at + 2);
        owner = owner.substr(0, at);
      } else if (!expect("::") || !word(fn, "a function of " + owner)) {
        return s;
      }
      while (accept("::")) {
        if (!word(more, "a function")) return s;
        fn += "::" + more;
      }
      const std::string fname = owner == name ? fn : owner + "::" + fn;
      const Function* f = g.function(fname);
      if (!f) { fail(s.tok, "callback<&" + owner + "::" + fn + ">: no such function"); return s; }
      if (!expect(">") || !is("(")) { expect("("); return s; }
      std::vector<std::pair<std::string, std::string>> params{{"function", fname}};
      const bool bound = !f->inputs.empty() && f->inputs[0].ref;
      if (bound && !ref_places(*f, 1, params)) return s;
      ++p;
      const int node = make("func.callback", s.tok, std::move(params));
      if (node < 0) return s;
      if (bound) {
        ++p;  // (the variable's name)
        if (!place_rest(node, ref_key(f->inputs[0].name, ""))) return s;
      }
      if (!expect(")", "(a Callback binds one place: callback<&" + owner + "::" + fn + ">(" + (bound ? f->inputs[0].name : std::string()) + "))")) return s;
      s.node = node;
      s.root = true;
      return s;
    }
    if (const Function* f = g.function(t.s)) {
      const std::string fname = f->name;
      const std::size_t inputs = f->inputs.size();
      if (!is("(")) { fail(s.tok, fname + " is a function: " + fname + "(...)"); return s; }
      std::vector<std::pair<std::string, std::string>> params{{"function", fname}};
      if (!ref_places(*f, 1, params)) return s;
      ++p;
      const int node = make("func.pure", s.tok, std::move(params));
      Args a{*this};
      if (node < 0 || !call_args(node, fname, a)) return s;
      if (!expect(")", "(" + fname + " takes " + std::to_string(inputs) + " value(s))")) return s;
      s.node = node;
      if (accept(".")) word(s.pin, "the result's name");
      else s.root = true;
      return s;
    }
    if (Variable named; variable_here(t.s, named)) {
      // (a place is read as C++ reads it: Held.Damage, Cars[i].Wheels[j].Slip)
      std::size_t q = 0;
      std::string path;
      if (!path_ahead(q, path) || !place_fits(named.name, path, p - 1, false)) return s;
      std::vector<std::pair<std::string, std::string>> params = naming(t.s);
      if (!path.empty()) params.push_back({"path", path});
      const int node = make("var.get", s.tok, std::move(params));
      if (node < 0 || !place_rest(node)) return s;
      s.node = node;
      s.root = true;
      return s;
    }
    auto fn = node_fns.find(t.s);
    if (fn != node_fns.end()) {
      if (fn->second->kind != NodeKind::pure) { fail(s.tok, t.s + " is a step, not a value: it stands on a line of its own"); return s; }
      if (fn->second->type == "var.get") { fail(s.tok, "a variable is read by its name"); return s; }
      if (fn->second->type == "func.pure") { fail(s.tok, "a function's value is Function(values).result"); return s; }
      if (fn->second->type == "math.formula") { fail(s.tok, "a formula is kern::formula<f32>([](auto a) { return ...; }, value)"); return s; }
      s = pure_call(fn->second, s.tok);
      if (failed()) return s;
      if (accept(".")) {
        s.root = false;
        word(s.pin, "the output's name");
      }
      return s;
    }
    if (t.s == "entry") fail(s.tok, "entry is the exec input a go method is entered through: only its first step takes it");
    else if (const FunctionPin* l = scope.function ? scope.function->local(t.s) : nullptr; l && l->ref)
      fail(s.tok, "the const reference " + t.s + " is read from where it is declared to the end of its braces - not here");
    else
      fail(s.tok, "\"" + t.s + "\" is not known here: no variable, no function, no node" +
                      (scope.root < 0 ? " (after a wait or in a go method, an event's or function's values are read as n<id>.<name>)" : ""));
    return s;
  }
  /// kern::formula<u32, f32>([](auto a, auto s) { return ...; }, a's value, s's value): the types of the inputs, in the
  /// order the formula first reads them; the lambda's parameters are those names, its body the formula (logic.h, Formula).
  Src formula(std::size_t tok) {
    Src s;
    s.tok = tok;
    const std::string form = "kern::formula<u32, f32>([](auto a, auto s) { return ...; }, values): the types of the inputs, a parameter for each";
    if (!is("<")) { fail(p, form); return s; }
    ++p;
    std::string types;
    std::vector<std::size_t> type_toks;
    while (!is(">")) {
      TypeRef t;
      type_toks.push_back(p);
      const std::size_t at = p;
      if (!type_here(t)) return s;
      if (!is_number(t.type)) { fail(at, "an input of a formula is a number (bool, i8 ... i64, u8 ... u64, f32, f64), not " + cpp_type(t)); return s; }
      types += (types.empty() ? "" : " ") + std::string(num::kind_name(kind_of(t.type)));
      if (!accept(",")) break;
    }
    if (!expect(">", "(" + form + ")") || !expect("(") || !expect("[") || !expect("]") || !expect("(")) return s;
    std::vector<std::string> names;
    while (!is(")")) {
      std::string nm;
      if (!expect("auto", "(" + form + ")")) return s;
      if (!word(nm, "the input's name")) return s;
      names.push_back(nm);
      if (!accept(",")) break;
    }
    if (!expect(")") || !expect("{") || !expect("return")) return s;
    const std::size_t from = peek().begin;
    int depth = 0;
    while (peek().kind != Tok::end && !(depth == 0 && (is(";") || is("}")))) {
      if (is("(")) ++depth;
      if (is(")")) --depth;
      ++p;
    }
    std::string body(text.substr(from, peek().begin - from));
    const std::size_t body_tok = p;
    if (!expect(";") || !expect("}")) return s;
    const Formula f(body, types);
    if (f.inputs() != names && (f.ok() || f.inputs().size() >= names.size())) {
      std::string want;
      for (const std::string& in : f.inputs()) want += (want.empty() ? "auto " : ", auto ") + in;
      fail(tok, "the formula reads (" + want + "): the lambda's parameters are exactly these, in this order");
      return s;
    }
    if (type_toks.size() != names.size()) { fail(tok, "one type for each input of the formula (" + std::to_string(names.size()) + "): kern::formula<...>"); return s; }
    if (!f.ok()) { fail(body_tok, "the formula: " + f.error()); return s; }
    const int node = make("math.formula", tok, {{"formula", f.text()}, {"types", f.types_text()}});
    if (node < 0) return s;
    Args a{*this};
    a.first = false;  // (the lambda was the first argument)
    if (!args_of(node, a, "this formula")) return s;
    if (!expect(")", "(one value per input of the formula)")) return s;
    s.node = node;
    s.root = true;
    return s;
  }

  // ---- statements ----
  /// The node a statement is: the first one of a go method gets the method's number.
  int step(int node, std::size_t tok) {
    if (node >= 0 && scope.go) declare(scope.go, node, tok);
    scope.go = 0;
    entry_now = scope.entry;
    scope.entry = false;
    scope.first = false;
    return node;
  }
  /// The arguments of a step in front of its values: its member n<id>, the exec input it is
  /// entered through when it has several, then the variable it changes. `entry`: that input
  /// ("": the first).
  bool head(int node, Args& a, std::string& entry) { return member_and_entry(node, a, entry) && object_arg(node, a) && variable_args(node, a); }
  /// `*this` - the object the function a setting names runs on (runs_function), where the node has one.
  bool object_arg(int node, Args& a) {
    const Made& m = made[static_cast<std::size_t>(node)];
    if (!runs_function(*m.def, m.node)) return true;
    if (!a.more() || !is("*") || peek(1).kind != Tok::id || peek(1).s != "this")
      return fail(p, node_name(m.def->type) + ": its function runs on the Blueprint's object, which comes first: *this");
    p += 2;
    return true;
  }
  bool member_and_entry(int node, Args& a, std::string& entry) {
    const Made& m = made[static_cast<std::size_t>(node)];
    if (!member_arg(node, a)) return false;
    const std::vector<std::string> ins = exec_pins(node, true);
    entry.clear();
    if (ins.size() < 2) return true;
    std::string list;
    for (const std::string& in : ins) list += (list.empty() ? "\"" : ", \"") + in + "\"";
    if (!a.more()) return fail(p, node_name(m.def->type) + " has several exec inputs: say which one (" + list + ")");
    if (is("entry") && entry_now) {
      ++p;  // (whatever its callers name: go<id>("pin"))
      return true;
    }
    const std::size_t at = p;
    if (!string(entry, "the exec input (" + list + ")")) return false;
    if (std::find(ins.begin(), ins.end(), entry) == ins.end()) return fail(at, node_name(m.def->type) + " has no exec input \"" + entry + "\" (" + list + ")");
    return true;
  }
  /// Place = value   Place += value   ("Variable" has been read): the Set or Add it is, up to and
  /// including the "=" (-1: refused). A place is the variable, or what .Field and [index] lead to
  /// from it: Heat = value;   Held.Damage = value;   Cars[i].Wheels[j].Slip += value;
  int place_step(const std::string& var, std::size_t at) {
    std::size_t q = 0;
    std::string path;
    if (!path_ahead(q, path)) return -1;
    const bool add = is("+=", q);
    if (!place_fits(var, path, p - 1, true)) return -1;
    if (!add && !is("=", q)) { fail(p + q, var + " = value; or " + var + " += value; expected, not " + shown(peek(q))); return -1; }
    std::vector<std::pair<std::string, std::string>> params = naming(var);
    if (!path.empty()) params.push_back({"path", path});
    const int node = step(make(add ? "var.add" : "var.set", at, std::move(params)), at);
    if (node < 0 || !place_rest(node)) return -1;
    ++p;  // (the "=" or "+=")
    return node;
  }
  /// A body in braces: "{" has been read; reads up to and including "}".
  Ends block(Ends open, bool keep_scope = true) {
    const Scope saved = scope;
    const std::vector<std::string> refs = refs_open;   // (the const references declared in the braces end with them)
    if (!keep_scope) refs_open.clear();
    if (!keep_scope) {
      // (a lambda that keeps nothing but this: the parameters of the method around it are gone)
      scope.root = -1;
      scope.function = nullptr;
    }
    scope.first = false;
    scope.entry = false;
    scope.go = 0;
    Ends r = list(std::move(open));
    expect("}");
    const int column = scope.column;
    scope = saved;
    scope.column = column;
    refs_open = refs;
    return r;
  }
  /// What follows a latent step: [this] { ... }
  bool later(int node, const std::string& out_pin) {
    if (!expect("[") || !expect("this", "(what runs later keeps nothing but this)") || !expect("]") || !expect("{")) return false;
    block({{node, out_pin}}, false);
    return !failed();
  }
  /// The statements up to the closing "}" (not read). `open`: the exec outputs that lead to the
  /// first one. Returns the exec outputs the list leaves through.
  Ends list(Ends open) {
    while (!failed() && !is("}")) {
      if (peek().kind == Tok::end) { fail(p, "\"}\" is missing"); break; }
      if (peek().kind == Tok::doc) { ++p; continue; }
      if (accept(";")) continue;
      const std::size_t at = p;
      // const auto n<id> = [&] { return value; };
      if (is("const") && is("auto", 1)) {
        p += 2;
        std::string var;
        if (!word(var, "n<id>")) break;
        const u32 id = numbered(var, "n");
        if (!id) { fail(at + 2, "a value with a name is called n<id> (n12), not \"" + var + "\""); break; }
        if (!expect("=") || !expect("[") || !expect("&") || !expect("]") || !expect("{") || !expect("return")) break;
        const Src s = value();
        if (failed()) break;
        if (!s.root) { fail(s.tok, var + " names one value node: a variable, a function's value or a node's call"); break; }
        if (!declare(id, s.node, at + 2) || !expect(";") || !expect("}") || !expect(";")) break;
        continue;
      }
      // (void)value;   a value nothing reads
      if (is("(") && is("void", 1) && is(")", 2)) {
        p += 3;
        const Src s = value();
        if (failed()) break;
        if (!s.root) { fail(s.tok, "(void) keeps a value node nothing reads: a variable, a function's value or a node's call"); break; }
        if (!expect(";")) break;
        continue;
      }
      // n<id> = {a, b};   an event's or a function's values, for whoever reads them elsewhere
      if (peek().kind == Tok::id && numbered(peek().s, "n") && is("=", 1) && is("{", 2)) {
        if (!scope.first || scope.root < 0) { fail(at, "\"" + peek().s + " = {...};\" publishes an event's or a function's values: it is the first line of its method"); break; }
        const u32 id = numbered(peek().s, "n");
        p += 3;
        std::string want, got;
        for (const PinDef& pd : made[static_cast<std::size_t>(scope.root)].out) if (pd.type != PinType::exec) want += (want.empty() ? "" : ", ") + pd.id;
        while (peek().kind == Tok::id) {
          got += (got.empty() ? "" : ", ") + toks[p++].s;
          if (!accept(",")) break;
        }
        if (got != want) { fail(at, "n" + std::to_string(id) + " = {" + want + "}; - all the method's parameters, in their order"); break; }
        if (!expect("}") || !expect(";") || !declare(id, scope.root, at)) break;
        published.insert(scope.root);
        scope.first = false;
        continue;
      }
      bool leads = scope.go != 0, ended = false;
      for (const End& e : open) (e.node >= 0 ? leads : ended) = true;
      if (!leads) {
        fail(at, "nothing leads here: the path ended above (after return, a wait, a Sequence or go<id>()). Put it before that, or into the braces it belongs to");
        break;
      }
      if (ended) {
        fail(at, "one of the paths above has ended (after a wait, a Sequence, a step without exec output or go<id>()), but C++ would go on with this line on that path too: write "
                 "it into the braces of the paths it belongs to");
        break;
      }
      open = statement(std::move(open));
    }
    return open;
  }
  Ends statement(Ends in) {
    const std::size_t at = p;
    const Tok t = peek();
    // the check around a call that holds an entry of a list of any length while its function may run handlers
    // (Writer::held_lists): it follows from the graph and is read as nothing -
    // const kern::logic::Held held_12(Cars, ...);  ...  held_after(held_12);
    const bool held_name = peek(6).kind == Tok::id && peek(6).s.rfind("held_", 0) == 0;
    if (is("const") && is("kern", 1) && is("::", 2) && is("logic", 3) && is("::", 4) && is("Held", 5) && held_name && is("(", 7)) {
      p += 8;
      for (int depth = 1; depth > 0 && peek().kind != Tok::end; ++p) depth += is("(") ? 1 : is(")") ? -1 : 0;
      expect(";");
      return in;
    }
    if (is("held_after") && is("(", 1) && peek(2).kind == Tok::id && peek(2).s.rfind("held_", 0) == 0 && is(")", 3)) {
      p += 4;
      expect(";");
      return in;
    }
    // const Type& name = value;   a const reference of a function: a name for what it is given - read from here to the end
    // of the braces it stands in, never set again (a local variable that is a reference, FunctionPin::ref and constant;
    // check() says where one may stand)
    if (is("const") && !is("auto", 1) && !is("kern", 1) && scope.function) {
      ++p;
      const std::size_t type_at = p;
      TypeRef type;
      if (!type_here(type)) {
        if (!failed()) fail(type_at, "const Type& name = value; - a const reference: its type, not " + shown(peek()));
        return {};
      }
      if (!expect("&", "- a const reference is const Type& name = value;")) return {};
      const std::size_t name_at = p;
      std::string name;
      if (!word(name, "the const reference's name")) return {};
      Function* f = g.function(scope.function->name);
      if (f->local(name) || f->input(name) || f->output(name)) { fail(name_at, "the function " + f->name + " has a local variable, an input or an output called " + name + " already"); return {}; }
      if (g.variable(name) || g.function(name)) { fail(name_at, "the const reference " + name + " of " + f->name + " has the name of a variable or a function"); return {}; }
      FunctionPin l;
      l.name = name;
      l.type = type.type;
      l.of = type.of;
      l.count = type.count;
      l.ref = l.constant = true;
      l.value = zero_of(type, g).to_json(g, type);
      f->locals.push_back(std::move(l));
      scope.function = f;
      if (!expect("=", "- a const reference is given what it names where it is declared: const Type& name = value;")) return {};
      const int node = step(make("var.set", at, naming(name)), at);
      if (node < 0) return {};
      enter(in, node, "", at);
      const Src s = value();
      if (failed() || !bind(node, data_inputs(node).front(), s) || !expect(";")) return {};
      refs_open.push_back(name);   // (named from here on: not in what it is given)
      return {out(node, 0)};
    }
    if (accept("return")) {
      scope.first = false;
      if (!scope.function) {
        // not in a function's own body: the path ends
        if (!accept(";")) fail(at, "only a function's own body returns values: not an event, not what runs after a wait, not a go method");
        return {};
      }
      const Function f = *scope.function;
      const std::string gives = "(" + f.name + " gives " + std::to_string(f.outputs.size()) + " value(s))";
      if (accept(";")) {
        if (!f.outputs.empty()) { fail(at, f.name + " gives " + std::to_string(f.outputs.size()) + " value(s): return {...}; (or return {}; for the defaults)"); return {}; }
        const int node = step(make("func.return", at, {{"function", f.name}}), at);
        if (node >= 0) enter(in, node, "", at);
        return {};
      }
      if (!expect("{")) return {};
      if (f.outputs.empty()) { fail(at, f.name + " gives nothing: return;"); return {}; }
      if (accept("}")) {
        // return {};   no Return node: the path ends and the outputs keep their defaults
        expect(";");
        return {};
      }
      const int node = step(make("func.return", at, {{"function", f.name}}), at);
      if (node < 0) return {};
      enter(in, node, "", at);
      bool first = true;
      for (int k : data_inputs(node)) {
        if (!first && !expect(",", gives)) return {};
        first = false;
        const Src s = value();
        if (failed() || !bind(node, k, s)) return {};
      }
      if (!expect("}", gives) || !expect(";")) return {};
      return {};
    }
    if (accept("if")) {
      if (!expect("(")) return {};
      auto fn = peek().kind == Tok::id ? node_fns.find(peek().s) : node_fns.end();
      if (fn != node_fns.end() && fn->second->kind != NodeKind::pure) {
        // if (flow_do_once(...)) { }   a step that decides whether the path goes on
        const NodeDef* def = fn->second;
        const std::string fname = node_name(def->type);
        const std::size_t name = p++;
        const int node = step(make_named(def, name), name);
        if (node < 0 || !expect("(")) return {};
        const std::vector<std::string> outs = exec_pins(node, false);
        if (def->type == "flow.switch_enum") { fail(name, fname + " goes on at the enum's value: switch (" + fname + "<AnEnum>(...)) { case AnEnum::Value: { } break; }"); return {}; }
        if (def->latent || def->loop || outs.size() != 1 || def->kind != NodeKind::flow) {
          fail(name, fname + " does not decide whether the path goes on: " +
                         (outs.size() >= 2 && !def->latent && !def->loop ? "switch (" + fname + "(...)) { case 0: { } break; }" : "it stands on a line of its own"));
          return {};
        }
        Args a{*this};
        std::string entry;
        if (!head(node, a, entry) || !args_of(node, a, fname) || !expect(")", "(" + takes(node, fname) + ")") || !expect(")") || !expect("{")) return {};
        enter(in, node, entry, name);
        Ends ends = block({{node, outs[0]}});
        if (is("else")) fail(p, fname + " has one way on, no else");
        return ends;
      }
      const int node = step(make("flow.branch", at), at);
      if (node < 0) return {};
      enter(in, node, "", at);
      const Src s = value();
      if (failed() || !bind(node, data_inputs(node).front(), s) || !expect(")") || !expect("{")) return {};
      Ends ends = block({out(node, 0)});
      if (failed()) return {};
      Ends other{out(node, 1)};
      if (accept("else")) {
        if (is("if")) other = statement(std::move(other));  // else if (...): an if in the else
        else if (expect("{")) other = block(std::move(other));
      }
      ends.insert(ends.end(), other.begin(), other.end());
      return ends;
    }
    if (accept("switch")) {
      if (!expect("(")) return {};
      const std::size_t name = p;
      auto fn = peek().kind == Tok::id ? node_fns.find(peek().s) : node_fns.end();
      if (fn == node_fns.end() || fn->second->kind == NodeKind::pure) { fail(p, "switch (...) takes a step with several exec outputs (flow_switch_int, flow_flip_flop ...)"); return {}; }
      ++p;
      const NodeDef* def = fn->second;
      const std::string fname = node_name(def->type);
      const int node = step(make_named(def, name), name);
      if (node < 0 || !expect("(")) return {};
      const std::vector<std::string> outs = exec_pins(node, false);
      // Switch on Enum: its cases are the enum's values, by their names (case Mode::Open:).
      const EnumType* values = def->type == "flow.switch_enum" ? g.enumeration(made[static_cast<std::size_t>(node)].node.param("enum")) : nullptr;
      if (def->latent || def->loop || (outs.size() < 2 && !values)) { fail(name, fname + " has no several ways on to switch between"); return {}; }
      Args a{*this};
      std::string entry;
      if (!head(node, a, entry) || !args_of(node, a, fname) || !expect(")", "(" + takes(node, fname) + ")") || !expect(")") || !expect("{")) return {};
      enter(in, node, entry, name);
      Ends ends;
      std::vector<bool> written(outs.size(), false);
      while (!failed() && accept("case")) {
        i64 k = 0;
        const std::size_t which = p;
        if (values) {
          if (peek().kind != Tok::id || peek().s != values->name || !is("::", 1)) {
            fail(which, "a case of " + fname + "<" + values->name + "> is one of the enum's values: case " + values->name + "::" + (values->values.empty() ? std::string("Value") : values->values[0]) + ":");
            return {};
          }
          Value v;
          literal_here(v);
          if (failed()) return {};
          k = v.i;
        } else if (!integer(k, "the exec output's number")) {
          return {};
        }
        if (k < 0 || static_cast<std::size_t>(k) >= outs.size()) { fail(which, fname + " has the exec outputs 0 to " + std::to_string(outs.size() - 1)); return {}; }
        if (written[static_cast<std::size_t>(k)]) {
          fail(which, "case " + (values ? values->name + "::" + values->values[static_cast<std::size_t>(k)] : std::to_string(k)) + " is there twice");
          return {};
        }
        written[static_cast<std::size_t>(k)] = true;
        if (!expect(":") || !expect("{")) return {};
        Ends arm = block({{node, outs[static_cast<std::size_t>(k)]}});
        ends.insert(ends.end(), arm.begin(), arm.end());
        if (failed() || !expect("break", "(every case ends with break;)") || !expect(";")) return {};
      }
      if (!expect("}")) return {};
      for (std::size_t k = 0; k < outs.size(); ++k) if (!written[k]) ends.push_back({node, outs[k]});
      return ends;
    }
    if (accept("while")) {
      const int node = step(make("flow.while", at), at);
      if (node < 0 || !expect("(") || !expect("loop", "- a While Loop is while (loop(condition)) { }") || !expect("(")) return {};
      enter(in, node, "", at);
      const Src s = value();
      if (failed() || !bind(node, data_inputs(node).front(), s) || !expect(")") || !expect(")") || !expect("{")) return {};
      block({out(node, 0)});
      return {out(node, 1)};
    }
    if (accept("for")) {
      // for (auto it<id> = flow_for(n<id>, first, last); it<id>.next();) { }
      std::string it;
      if (!expect("(") || !expect("auto") || !word(it, "it<id>")) return {};
      const u32 id = numbered(it, "it");
      if (!id) { fail(at + 3, "a loop's iterator is called it<id> (it12), not \"" + it + "\""); return {}; }
      if (!expect("=")) return {};
      const std::size_t name = p;
      auto fn = peek().kind == Tok::id ? node_fns.find(peek().s) : node_fns.end();
      if (fn == node_fns.end() || !fn->second->loop) { fail(p, "a loop expected (flow_for ...), not " + shown(peek())); return {}; }
      ++p;
      const std::string fname = node_name(fn->second->type);
      const int node = step(make_named(fn->second, name), name);
      if (node < 0 || !expect("(")) return {};
      Args a{*this};
      std::string entry;
      if (!head(node, a, entry) || !declare(id, node, at + 3) || !args_of(node, a, fname) || !expect(")", "(" + takes(node, fname) + ")") || !expect(";")) return {};
      std::string again;
      const std::size_t cond = p;
      if (!word(again, "it<id>.next()") || !expect(".") || !expect("next") || !expect("(") || !expect(")") || !expect(";") || !expect(")") || !expect("{")) return {};
      if (again != it) { fail(cond, "the loop goes on while " + it + ".next()"); return {}; }
      enter(in, node, entry, name);
      const std::vector<std::string> outs = exec_pins(node, false);
      if (outs.empty()) { fail(name, fname + " has no body"); return {}; }
      block({{node, outs[0]}});
      return outs.size() > 1 ? Ends{{node, outs[1]}} : gone();
    }
    if (accept("{")) {
      // { } { } ...   a Sequence; statements after the last block are one more block
      const int node = step(make("flow.sequence", at, {{"count", "16"}}), at);
      if (node < 0) return {};
      enter(in, node, "", at);
      std::size_t count = 0;
      for (;;) {
        if (count >= 16) { fail(at, "a Sequence has at most 16 outputs"); return {}; }
        block({out(node, count)});
        ++count;
        if (failed() || !accept("{")) break;
      }
      if (!failed() && !is("}")) {
        if (count >= 16) { fail(at, "a Sequence has at most 16 outputs"); return {}; }
        list({out(node, count)});
        ++count;
      }
      Made& m = made[static_cast<std::size_t>(node)];
      m.node.set_param("count", std::to_string(count));
      m.in.clear();
      m.out.clear();
      lib.pins(m.node, g, m.in, m.out);
      return gone();
    }
    if (t.kind != Tok::id) { fail(at, shown(t) + " starts no statement"); return {}; }
    for (const char* no : {"break", "continue", "goto", "do", "try", "throw", "else", "case", "default"})
      if (t.s == no) { fail(at, std::string("\"") + no + "\" is not part of the notation here"); return {}; }
    // go<id>();   a wire to a step that is a method of its own
    if (const u32 id = numbered(t.s, "go")) {
      p += 1;
      std::string pin;
      if (!expect("(")) return {};
      if (!is(")") && !string(pin, "the exec input")) return {};
      if (!expect(")") || !expect(";")) return {};
      enter(in, -1, pin, at, id);
      scope.first = false;
      return gone();
    }
    if (std::string var; bound_ahead(var)) {
      // a place of the engine: n12.result[i].to = value;   n12.result.Score += value;
      p += 3;
      const int node = place_step(var, at);
      if (node < 0) return {};
      enter(in, node, "", at);
      const Src s = value();
      if (failed() || !bind(node, data_inputs(node).front(), s) || !expect(";")) return {};
      return {out(node, 0)};
    }
    // n<id>.value = (Variable = value);   a Set / Add whose result is read
    if (numbered(t.s, "n") && is(".", 1) && is("=", 3) && is("(", 4)) {
      const u32 id = numbered(t.s, "n");
      const std::string pin = peek(2).s;
      p += 5;
      const std::size_t name = p;
      std::string var;
      if (bound_ahead(var)) p += 3;  // (a place of the engine: n12.result[i].to)
      else if (!word(var, "a variable")) return {};
      else if (Variable named; !variable_here(var, named)) { fail(name, "\"" + var + "\" is no variable: n<id>.value = (Variable = value); keeps what a Set gave"); return {}; }
      const int node = place_step(var, at);  // n<id>.value = (Variable = value);   ... (Place.Field = value);
      if (node < 0 || !declare(id, node, at)) return {};
      enter(in, node, "", at);
      const Src s = value();
      if (failed() || !bind(node, data_inputs(node).front(), s) || !expect(")") || !expect(";")) return {};
      bool has = false;
      for (const PinDef& pd : made[static_cast<std::size_t>(node)].out) has = has || (pd.type != PinType::exec && pd.id == pin);
      if (!has) { fail(at + 2, "a Set gives \"value\": n" + std::to_string(id) + ".value = (" + var + " ...);"); return {}; }
      return {out(node, 0)};
    }
    // n<id> = Function(...);
    if (numbered(t.s, "n") && is("=", 1)) {
      const u32 id = numbered(t.s, "n");
      p += 2;
      const std::size_t name = p;
      std::string fn;
      if (!word(fn, "a function")) return {};
      const Function* f = g.function(fn);
      if (!f) { fail(name, "\"" + fn + "\" is no function of this Blueprint (n<id> = Function(...); keeps what a called function gave)"); return {}; }
      return call_function(std::move(in), f->name, id, at);
    }
    if (Variable named; root_here(t.s, named) != Graph::Root::none) {
      // Variable = value;   Variable += value;   Variable.Field = value;   (an input that is only read: place_step says so)
      const std::string var = named.name;
      p += 1;
      const int node = place_step(var, at);
      if (node < 0) return {};
      enter(in, node, "", at);
      const Src s = value();
      if (failed() || !bind(node, data_inputs(node).front(), s) || !expect(";")) return {};
      return {out(node, 0)};
    }
    if (const Function* f = g.function(t.s)) {
      p += 1;
      return call_function(std::move(in), f->name, 0, at);
    }
    auto fn = node_fns.find(t.s);
    if (fn == node_fns.end()) {
      if (t.s == "list_set") fail(at, "an entry of a list is set at its place: List[index] = value;");
      else if (t.s == "struct_set_field") fail(at, "a struct's field is set by its name: Variable.Field = value;");
      else fail(at, "\"" + t.s + "\" starts no statement: no variable, no function, no node");
      return {};
    }
    // a step called by its function's name
    const NodeDef* def = fn->second;
    const std::string fname = node_name(def->type);
    p += 1;
    if (def->type == "var.set" || def->type == "var.add") { fail(at, "a variable is set by its name: Heat = value; or Heat += value; - and a place in it likewise: Held.Damage = value;"); return {}; }
    if (def->type == "func.call") { fail(at, "a function is called by its name: Function(values);"); return {}; }
    if (def->kind == NodeKind::pure) { fail(at, fname + " is a value: alone on a line it does nothing"); return {}; }
    if (def->kind == NodeKind::event) { fail(at, fname + " is an event: KERN_EVENT(on<id>, " + fname + ")"); return {}; }
    if (def->loop) { fail(at, fname + " is a loop: for (auto it<id> = " + fname + "(...); it<id>.next();) { }"); return {}; }
    if (def->type == "flow.branch") { fail(at, "a Branch is if (value) { } else { }"); return {}; }
    if (def->type == "flow.sequence") { fail(at, "a Sequence is { } { }"); return {}; }
    if (def->type == "flow.while") { fail(at, "a While Loop is while (loop(value)) { }"); return {}; }
    if (def->type == "flow.switch_enum") { fail(at, fname + " goes on at the enum's value: switch (" + fname + "<AnEnum>(...)) { case AnEnum::Value: { } break; }"); return {}; }
    if (def->type == "func.call_on") return call_on(std::move(in), def, at);
    const int node = step(make_named(def, at), at);
    if (node < 0 || !expect("(")) return {};
    const std::vector<std::string> outs = exec_pins(node, false);
    if (!def->latent && outs.size() >= 2) { fail(at, fname + " has several ways on: switch (" + fname + "(...)) { case 0: { } break; }"); return {}; }
    if (!def->latent && outs.size() == 1 && def->kind == NodeKind::flow) { fail(at, fname + " decides whether the path goes on: if (" + fname + "(...)) { }"); return {}; }
    Args a{*this};
    std::string entry;
    if (!head(node, a, entry) || !args_of(node, a, fname)) return {};
    enter(in, node, entry, at);
    if (def->latent) {
      if (!a.more()) { fail(p, fname + " waits: what follows it is its last argument, [this] { ... }"); return {}; }
      if (is("[")) {
        if (outs.size() != 1) { fail(p, fname + " has " + std::to_string(outs.size()) + " ways on: {{\"" + (outs.empty() ? std::string() : outs[0]) + "\", [this] { ... }}, ...}"); return {}; }
        if (!later(node, outs[0])) return {};
      } else {
        if (!expect("{", "(or [this] { ... })")) return {};
        std::set<std::string> seen;
        while (!failed() && accept("{")) {
          std::string out_pin;
          const std::size_t which = p;
          if (!string(out_pin, "the exec output")) return {};
          if (std::find(outs.begin(), outs.end(), out_pin) == outs.end()) { fail(which, fname + " has no exec output \"" + out_pin + "\""); return {}; }
          if (!seen.insert(out_pin).second) { fail(which, "\"" + out_pin + "\" is there twice"); return {}; }
          if (!expect(",") || !later(node, out_pin) || !expect("}")) return {};
          if (!accept(",")) break;
        }
        if (!expect("}")) return {};
      }
      if (!expect(")") || !expect(";")) return {};
      return gone();
    }
    if (!expect(")", "(" + takes(node, fname) + ")") || !expect(";")) return {};
    return outs.empty() ? gone() : Ends{{node, outs[0]}};
  }
  /// func_call_on<"Fn">(target, kern::out(n7.a, n7.b), values...);   (func_call_on has been read)
  /// kern::out names the call's member and all of the function's outputs in their order - or
  /// nothing, when nothing reads what the call gave.
  Ends call_on(Ends in, const NodeDef* def, std::size_t at) {
    const int node = step(make_named(def, at), at);
    if (node < 0 || !expect("(")) return {};
    const std::string fn = made[static_cast<std::size_t>(node)].node.param("function");
    if (!g.function(fn)) { fail(at, "\"" + fn + "\" is no function this Blueprint has or declares (KERN_EXTERN " + fn + "(...);)"); return {}; }
    enter(in, node, "", at);
    const std::vector<int> ins = data_inputs(node);
    const Src target = value();
    if (failed() || !bind(node, ins.front(), target)) return {};
    std::vector<std::string> gives;
    for (const PinDef& pd : made[static_cast<std::size_t>(node)].out) if (pd.type != PinType::exec) gives.push_back(pd.id);
    std::string all;
    for (const std::string& o : gives) all += (all.empty() ? "" : ", ") + o;
    const std::string form = "kern::out(" + (gives.empty() ? std::string() : "n<id>." + gives.front() + (gives.size() > 1 ? ", ..." : "")) + ")";
    if (!expect(",", "(then " + form + ")") || !expect("kern", "(" + form + ")") || !expect("::") || !expect("out") || !expect("(")) return {};
    std::size_t k = 0;
    while (!is(")")) {
      const std::size_t where = p;
      const u32 id = peek().kind == Tok::id ? numbered(peek().s, "n") : 0;
      if (!id || !is(".", 1) || peek(2).kind != Tok::id) { fail(where, form + ": the member of this call and the function's outputs"); return {}; }
      if (k >= gives.size() || peek(2).s != gives[k]) { fail(where + 2, fn + (gives.empty() ? " gives nothing: kern::out()" : " gives " + all + ": kern::out names all of them, in their order - or none")); return {}; }
      if (!declare(id, node, where)) return {};
      p += 3;
      ++k;
      if (!accept(",")) break;
    }
    if (!expect(")")) return {};
    if (k != 0 && k != gives.size()) { fail(p - 1, fn + " gives " + all + ": kern::out names all of them, in their order - or none"); return {}; }
    for (std::size_t i = 1; i < ins.size(); ++i) {
      if (!expect(",", "(" + takes(node, fn) + ")")) return {};
      const Src s = value();
      if (failed() || !bind(node, ins[i], s)) return {};
    }
    if (!expect(")", "(" + takes(node, fn) + ")") || !expect(";")) return {};
    return {out(node, 0)};
  }
  /// [n<id> = ]Function(...);   (the function's name has been read)
  /// The places a call gives the reference inputs of `f`, read ahead (the call's "(" stands
  /// `q` - 1 tokens ahead): the settings that name them (logic::ref_key) - the node's index inputs
  /// depend on them, so they are known before the node is made. call_args reads the values.
  bool ref_places(const Function& f, std::size_t q, std::vector<std::pair<std::string, std::string>>& params) {
    bool any = false;
    for (const FunctionPin& in : f.inputs) {
      if (is(")", q) || peek(q).kind == Tok::end) break;  // (fewer values than inputs: call_args says so)
      if (in.ref) {
        Variable named;
        if (peek(q).kind != Tok::id || root_here(peek(q).s, named) == Graph::Root::none)
          return fail(p + q, f.name + ": its input " + in.name + " is a reference - a place stands there, a variable or a field or a list entry in one, not " + shown(peek(q)));
        const std::string var = peek(q).s;
        const std::size_t name = q;
        std::string path;
        ++q;
        if (!path_ahead(q, path) || !place_fits(var, path, p + name, !in.constant)) return false;
        params.push_back({ref_key(in.name, "variable"), var});
        if (!path.empty()) params.push_back({ref_key(in.name, "path"), path});
        any = true;
      }
      // on behind the next comma that stands in no bracket (a node's settings stand in <>: outside a formula's braces nothing else does)
      int depth = 0, braces = 0;
      for (;; ++q) {
        const Tok& t = peek(q);
        if (t.kind == Tok::end) break;
        if (t.kind != Tok::punct) continue;
        if (t.s == "{") ++braces;
        else if (t.s == "}") --braces;
        if (t.s == "(" || t.s == "[" || t.s == "{" || (t.s == "<" && braces == 0)) ++depth;
        else if (t.s == ")" || t.s == "]" || t.s == "}" || (t.s == ">" && braces == 0)) {
          if (depth == 0) break;
          --depth;
        } else if (t.s == "," && depth == 0) {
          ++q;
          break;
        }
      }
    }
    if (any && scope.function) params.push_back({"scope", scope.function->name});
    return true;
  }
  /// The values of a call of the function `fn`, in the order of its inputs: a value for an input
  /// by value, the place (ref_places has read its shape) for a reference.
  bool call_args(int node, const std::string& fn, Args& a) {
    const Function* f = g.function(fn);
    if (!f) return false;
    for (const FunctionPin& in : f->inputs) {
      if (!a.more()) return fail(p, takes(node, fn));
      if (in.ref) {
        ++p;  // (the variable's name)
        if (!place_rest(node, ref_key(in.name, ""))) return false;
        continue;
      }
      int pin = -1;
      const Made& m = made[static_cast<std::size_t>(node)];
      for (std::size_t k = 0; k < m.in.size(); ++k)
        if (m.in[k].type != PinType::exec && m.in[k].id == in.name) pin = static_cast<int>(k);
      const Src v = value();
      if (failed() || pin < 0 || !bind(node, pin, v)) return false;
    }
    return true;
  }
  Ends call_function(Ends in, const std::string& fn, u32 id, std::size_t at) {
    std::vector<std::pair<std::string, std::string>> params{{"function", fn}};
    const Function* f = g.function(fn);
    if (!is("(")) { expect("("); return {}; }
    if (f && !ref_places(*f, 1, params)) return {};
    const int node = step(make("func.call", at, std::move(params)), at);
    if (node < 0 || !expect("(")) return {};
    if (id && !declare(id, node, at)) return {};
    enter(in, node, "", at);
    Args a{*this};
    if (!call_args(node, fn, a)) return {};
    if (!expect(")", "(" + takes(node, fn) + ")") || !expect(";")) return {};
    return {out(node, 0)};
  }

  // ---- the second pass: the bodies ----
  bool bodies_pass() {
    for (const Item& it : items) {
      if (failed()) break;
      p = it.open;
      scope = Scope();
      scope.body = ++bodies;
      refs_open.clear();
      switch (it.kind) {
        case Item::shared: {
          if (!expect("return")) break;
          const Src s = value();
          if (failed()) break;
          if (!s.root) { fail(s.tok, "n" + std::to_string(it.id) + "() is one value node: a variable, a function's value or a node's call"); break; }
          if (!declare(it.id, s.node, it.tok) || !expect(";")) break;
          expect("}");
          break;
        }
        case Item::function: {
          const int entry = make("func.entry", it.tok, {{"function", it.fn}});
          if (entry < 0) break;
          scope.root = entry;
          scope.function = g.function(it.fn);
          list({out(entry, 0)});
          expect("}");
          break;
        }
        case Item::event: {
          auto fn = node_fns.find(it.fn);
          if (fn == node_fns.end() || fn->second->kind != NodeKind::event || fn->second->type == "func.entry") { fail(it.tok, "\"" + it.fn + "\" is no event"); break; }
          const NodeDef* def = fn->second;
          if (it.params.size() != def->params.size()) { fail(it.tok, it.fn + settings_text(def)); break; }
          std::vector<std::pair<std::string, std::string>> params;
          for (std::size_t k = 0; k < it.params.size(); ++k) params.push_back({def->params[k].key, it.params[k]});
          const int node = make(def, it.tok, std::move(params));
          if (!declare(it.id, node, it.tok)) break;
          std::string want, got;
          for (const PinDef& pd : made[static_cast<std::size_t>(node)].out)
            if (pd.type != PinType::exec) want += (want.empty() ? "" : ", ") + cpp_type(TypeRef{pd.type, pd.of}) + " " + pd.id;
          for (const auto& [arg, type] : it.args) got += (got.empty() ? "" : ", ") + cpp_type(type) + " " + arg;
          if (want != got) { fail(it.tok, "the method of " + it.fn + " is void on" + std::to_string(it.id) + "(" + want + ")"); break; }
          scope.root = node;
          const std::vector<std::string> outs = exec_pins(node, false);
          list(outs.empty() ? Ends{} : Ends{{node, outs[0]}});
          expect("}");
          break;
        }
        case Item::go:
          scope.go = it.id;
          scope.entry = it.entry;
          list({});
          expect("}");
          if (!failed() && scope.go) fail(it.tok, "go" + std::to_string(it.id) + " is empty: its first statement is the step it stands for");
          break;
        case Item::loose:
          list({});
          expect("}");
          break;
      }
    }
    return !failed();
  }

  // ---- the layout ----
  struct Placed { u32 id; f32 x, y; std::string comment; std::size_t tok; };
  std::vector<Placed> placed;
  bool has_layout = false, has_next = false;
  bool layout() {
    if (!accept("KERN_LAYOUT")) return true;
    std::string type;
    const std::size_t at = p;
    if (!expect("(") || !word(type, "the struct's name") || !expect(")") || !expect("{")) return false;
    if (type != name) return fail(at + 1, "KERN_LAYOUT(" + name + ") - the layout of this struct");
    has_layout = true;
    while (!failed() && !is("}")) {
      std::string what;
      const std::size_t call = p;
      if (!word(what, "node, box or next_id") || !expect("(")) return false;
      i64 id = 0;
      if (!integer(id, "the id")) return false;
      if (id <= 0) return fail(call + 2, "an id is 1 or more");
      if (what == "node") {
        Placed pl;
        pl.id = static_cast<u32>(id);
        pl.tok = call;
        f64 x = 0, y = 0;
        if (!expect(",") || !number(x, "x") || !expect(",") || !number(y, "y")) return false;
        pl.x = static_cast<f32>(x);
        pl.y = static_cast<f32>(y);
        if (accept(",") && !string(pl.comment, "the comment")) return false;
        placed.push_back(std::move(pl));
      } else if (what == "box") {
        CommentBox c;
        c.id = static_cast<u32>(id);
        f64 x = 0, y = 0, w = 0, h = 0;
        if (!expect(",") || !number(x, "x") || !expect(",") || !number(y, "y") || !expect(",") || !number(w, "the width") || !expect(",") || !number(h, "the height") || !expect(",") ||
            !string(c.text, "the text"))
          return false;
        c.x = static_cast<f32>(x);
        c.y = static_cast<f32>(y);
        c.w = static_cast<f32>(w);
        c.h = static_cast<f32>(h);
        if (accept(",")) {
          i64 color = 0;
          if (!integer(color, "the colour (0xRRGGBB)")) return false;
          c.color = static_cast<u32>(color) & 0xffffffu;
        }
        g.comments.push_back(std::move(c));
      } else if (what == "next_id") {
        g.next_id = static_cast<u32>(id);
        has_next = true;
      } else {
        return fail(call, "a layout has node(id, x, y), box(id, x, y, w, h, \"text\") and next_id(n) - not \"" + what + "\"");
      }
      if (!expect(")") || !expect(";")) return false;
    }
    return expect("}");
  }

  // ---- everything together ----
  bool read() {
    if (!lex()) return false;
    for (const auto& d : lib.all()) node_fns[node_name(d->type)] = d.get();
    while (peek().kind == Tok::doc) ++p;
    if (!head()) return false;
    if (!declarations() || !expect("}") || !expect(";")) return false;
    const std::size_t after = p;
    if (!bodies_pass()) return false;
    p = after;
    if (!layout()) return false;
    if (peek().kind != Tok::end) return fail(p, "the Blueprint ends here: " + shown(peek()) + " is too much");
    if (!ids() || !wires()) return false;
    // (of its libraries it holds what it uses: their types, and how the functions look that it calls)
    if (!g.uses.empty()) {
      std::string why;
      if (!take_libraries(g, all ? *all : Blueprints(), &why, false, &lib)) return fail(0, why);
    }
    return checked();
  }

  /// struct Name : kern::Blueprint {                                   a Blueprint
  /// struct Name : virtual kern::Library {                             a library: it keeps nothing, others use it
  /// struct Name : virtual kern::Blueprint, virtual Random {           a Blueprint that uses the library Random
  /// struct Name : virtual kern::Library, virtual Types {              a library that uses one
  /// struct Name : kern::Blueprint, kern::Implements<kern::App> {      the object of an interface of the engine (Graph::implements)
  /// What it uses it has: the libraries' types, and their functions as Random::range(...).
  bool head() {
    if (!expect("struct") || !word(name, "the Blueprint's name") || !expect(":")) return false;
    const bool shared = accept("virtual");
    const std::size_t base = p;
    if (!expect("kern") || !expect("::")) return false;
    if (accept("Library")) {
      if (!shared) return fail(base, "a library is `struct " + name + " : virtual kern::Library` (virtual: the Blueprints that use it share what a Blueprint is)");
      g.library = true;
    } else if (!expect("Blueprint")) {
      return false;
    }
    while (accept(",")) {
      const std::size_t at = p;
      if (is("kern") && is("::", 1) && is("Implements", 2)) {   // (last: the interface of the engine it is the object of)
        p += 3;
        if (!expect("<")) return false;
        const std::size_t which = p;
        if (!is("kern")) return fail(p, "the interface of the engine by its C++ type expected (kern::Implements<kern::App>), not " + shown(peek()));
        if (!engine_class_here(g.implements)) return false;
        if (!engine_interface(g.implements)) return fail(which, "kern::Implements<" + engine_class_cpp(g.implements) + ">: the engine has no interface " + g.implements + " (" + interface_names() + ")");
        if (!expect(">")) return false;
        if (!is("{")) return fail(p, "kern::Implements<...> is the last base of a Blueprint");
        break;
      }
      if (!shared) return fail(base, "a Blueprint that uses libraries is `struct " + name + " : virtual kern::Blueprint, virtual <Library>`");
      if (!expect("virtual")) return false;
      std::string used;
      if (!word(used, "the library's name")) return false;
      if (g.uses_library(used)) return fail(at, "the library " + used + " is used twice");
      g.uses.push_back(used);
    }
    if (shared && !g.library && g.uses.empty()) return fail(base, "`virtual` is for a library (virtual kern::Library) and for a Blueprint that uses one (virtual kern::Blueprint, virtual <Library>)");
    if (!expect("{")) return false;
    if (g.uses.empty()) return true;
    // What the text may name of its libraries: their types, and every function of theirs.
    std::string why;
    for (const std::string& used : g.uses)  // (the engine's own libraries every reader has: kern/logic/engine_libraries.h)
      if (!project_given && !is_engine_library(used))
        return fail(base, "the text uses the library " + used + ": reading it needs the project's Blueprints (as a C++ compiler needs the library's text)");
    if (!take_libraries(g, *all, &why, true)) return fail(base, why);
    // A name of a library is written with it - Random::range(...), Random::rangeResult n5; -: one name.
    std::vector<Tok> merged;
    for (std::size_t k = 0; k < toks.size(); ++k) {
      if (k >= p && k + 2 < toks.size() && toks[k].kind == Tok::id && g.uses_library(toks[k].s) && toks[k + 1].kind == Tok::punct && toks[k + 1].s == "::" && toks[k + 2].kind == Tok::id) {
        Tok t = toks[k];
        t.s += "::" + toks[k + 2].s;
        merged.push_back(std::move(t));
        k += 2;
        continue;
      }
      merged.push_back(toks[k]);
    }
    toks = std::move(merged);
    return true;
  }

  u32 above_ids() const {
    u32 next = 1;
    for (const StateMachine& m : g.machines) {
      next = std::max(next, m.id + 1);
      for (const State& st : m.states) next = std::max(next, st.id + 1);
      for (const Transition& t : m.transitions) next = std::max(next, t.id + 1);
    }
    for (const CommentBox& c : g.comments) next = std::max(next, c.id + 1);
    return next;
  }
  /// Gives every node its id and its place: from the layout (which lists the nodes in the order
  /// the text names them), or new ones.
  bool ids() {
    std::set<u32> used;
    if (has_layout) {
      if (placed.size() != made.size())
        return fail(placed.empty() ? toks.size() - 1 : placed.back().tok, "the layout places " + std::to_string(placed.size()) + " node(s), the text names " + std::to_string(made.size()) +
                                                                                 ": one node(id, x, y) per node, in the order the text names them");
      for (std::size_t i = 0; i < made.size(); ++i) {
        Made& m = made[i];
        const Placed& pl = placed[i];
        if (m.declared && m.declared != pl.id)
          return fail(pl.tok, "the layout places node " + std::to_string(pl.id) + " here, but the text names n" + std::to_string(m.declared) + " at this point (" + node_name(m.def->type) +
                                  "): the nodes are listed in the order the text names them");
        if (!used.insert(pl.id).second) return fail(pl.tok, "node " + std::to_string(pl.id) + " is placed twice");
        m.node.id = pl.id;
        m.node.x = pl.x;
        m.node.y = pl.y;
        m.node.comment = pl.comment;
      }
    } else if (before) {
      adopt();
    } else {
      // No layout: the numbers the text gives, new ones for the rest, one row per body.
      u32 next = above_ids();
      for (const auto& [id, node] : declared) next = std::max(next, id + 1);
      std::map<int, int> rows;  // body -> the most values under one of its steps
      for (const Made& m : made) rows[m.body] = std::max(rows[m.body], m.row);
      std::map<int, f32> top;
      f32 y = 0;
      for (const auto& [body, deepest] : rows) {
        top[body] = y;
        y += 200.0f + 90.0f * static_cast<f32>(deepest);
      }
      for (Made& m : made) {
        m.node.id = m.declared ? m.declared : next++;
        m.node.x = 280.0f * static_cast<f32>(m.column) - (m.pure ? 120.0f : 0.0f);
        m.node.y = top[m.body] + (m.pure ? 60.0f + 90.0f * static_cast<f32>(m.row) : 0.0f);
      }
    }
    for (std::size_t i = 0; i < made.size(); ++i) declared[made[i].node.id] = static_cast<int>(i);
    if (!has_next) {
      u32 next = above_ids();
      for (const Made& m : made) next = std::max(next, m.node.id + 1);
      g.next_id = next;
    }
    return true;
  }

  /// No layout, but the Blueprint the text changes: every node it still has keeps its id, its
  /// place and its comment; new ones get new ids and stand next to the node before them.
  void adopt() {
    // The nodes of `before` in the order its own text names them.
    std::vector<const Node*> olds;
    {
      Shape shape(*before, lib);
      if (shape.build()) {
        Writer w(shape);
        w.write("Blueprint", false);
        for (int i : w.order) olds.push_back(shape.at(i).node);
      } else {
        for (const Node& n : before->nodes) olds.push_back(&n);
        std::sort(olds.begin(), olds.end(), [](const Node* a, const Node* b) { return a->id < b->id; });
      }
    }
    std::unordered_map<u32, int> old_by_id;
    for (std::size_t j = 0; j < olds.size(); ++j) old_by_id[olds[j]->id] = static_cast<int>(j);
    std::vector<int> match(made.size(), -1);
    std::vector<u8> used(olds.size(), 0);
    // 1. A node the text names (n12, on5, go9, it7) is that node - if it still is that kind of node.
    for (std::size_t i = 0; i < made.size(); ++i) {
      auto it = made[i].declared ? old_by_id.find(made[i].declared) : old_by_id.end();
      if (it == old_by_id.end()) continue;
      used[static_cast<std::size_t>(it->second)] = 1;  // (its number is spoken for either way)
      if (olds[static_cast<std::size_t>(it->second)]->type == made[i].node.type) match[i] = it->second;
    }
    // 2. The others in the order of the text: the best run of nodes of the same type that both
    //    texts have (the same settings and typed-in values count for more).
    std::vector<int> a, b;
    for (std::size_t i = 0; i < made.size(); ++i) if (match[i] < 0 && !made[i].declared) a.push_back(static_cast<int>(i));
    for (std::size_t j = 0; j < olds.size(); ++j) if (!used[j]) b.push_back(static_cast<int>(j));
    auto alike = [&](int i, int j) {
      const Node& x = made[static_cast<std::size_t>(i)].node;
      const Node& y = *olds[static_cast<std::size_t>(j)];
      if (x.type != y.type) return 0;
      int score = 2;
      bool same = true;
      for (const ParamDef& pd : made[static_cast<std::size_t>(i)].def->params) same = same && x.param(pd.key, pd.def) == y.param(pd.key, pd.def);
      score += same ? 2 : 0;
      same = x.values.size() == y.values.size();
      for (const auto& [pin, v] : x.values) {
        const json::Value* other = y.value(pin);
        same = same && other && json::stringify(*other) == json::stringify(v);
      }
      return score + (same ? 1 : 0);
    };
    if (!a.empty() && !b.empty() && a.size() * b.size() <= 4000000) {
      const std::size_t n = a.size(), m = b.size(), w = m + 1;
      std::vector<int> best((n + 1) * w, 0);
      for (std::size_t i = 1; i <= n; ++i)
        for (std::size_t j = 1; j <= m; ++j) {
          const int s = alike(a[i - 1], b[j - 1]);
          best[i * w + j] = std::max({best[(i - 1) * w + j], best[i * w + j - 1], s ? best[(i - 1) * w + j - 1] + s : 0});
        }
      for (std::size_t i = n, j = m; i > 0 && j > 0;) {
        const int s = alike(a[i - 1], b[j - 1]);
        if (s && best[i * w + j] == best[(i - 1) * w + j - 1] + s) {
          match[static_cast<std::size_t>(a[i - 1])] = b[j - 1];
          --i;
          --j;
        } else if (best[i * w + j] == best[(i - 1) * w + j]) --i;
        else --j;
      }
    } else {
      // (very large graphs: one pass, each node with the next one of its type)
      std::size_t j = 0;
      for (int i : a) {
        std::size_t k = j;
        while (k < b.size() && !alike(i, b[k])) ++k;
        if (k == b.size()) continue;
        match[static_cast<std::size_t>(i)] = b[k];
        j = k + 1;
      }
    }
    // 3. Ids and places.
    u32 next = std::max(before->next_id, above_ids());
    f32 bottom = 0;
    for (const Node& o : before->nodes) {
      next = std::max(next, o.id + 1);
      bottom = std::max(bottom, o.y);
    }
    for (const auto& [id, node] : declared) next = std::max(next, id + 1);
    std::unordered_map<int, int> last_step, last_any, values_under;  // per body: the nodes before, by the order of the text
    auto grid = [](f32 v) { return std::round(v / 8) * 8; };
    for (std::size_t i = 0; i < made.size(); ++i) {
      Made& m = made[i];
      if (match[i] >= 0) {
        const Node& o = *olds[static_cast<std::size_t>(match[i])];
        m.node.id = o.id;
        m.node.x = o.x;
        m.node.y = o.y;
        m.node.comment = o.comment;
      } else {
        m.node.id = m.declared ? m.declared : next++;
        auto step = last_step.find(m.body), any = last_any.find(m.body);
        if (m.pure && step != last_step.end()) {
          // a value: under the step before it
          const Node& s = made[static_cast<std::size_t>(step->second)].node;
          const int k = values_under[step->second]++;
          m.node.x = grid(s.x - 48);
          m.node.y = grid(s.y + 152 + 104 * static_cast<f32>(k));
        } else if (any != last_any.end()) {
          // a step: to the right of the node before it, a row lower (free of the next one)
          const Node& s = made[static_cast<std::size_t>(step != last_step.end() ? step->second : any->second)].node;
          m.node.x = grid(s.x + 288);
          m.node.y = grid(s.y + (m.pure ? 152 : 56));
        } else {
          // the first node of a new body: a new row below everything
          bottom += 280;
          m.node.x = 0;
          m.node.y = grid(bottom);
        }
        bottom = std::max(bottom, m.node.y);
      }
      last_any[m.body] = static_cast<int>(i);
      if (!m.pure) last_step[m.body] = static_cast<int>(i);
    }
    g.comments = before->comments;
    g.next_id = std::max(next, above_ids());
    has_next = true;
  }

  bool wires() {
    for (const DataWire& w : data_wires) {
      const Made& to = made[static_cast<std::size_t>(w.to)];
      int from = w.from.node;
      if (from < 0) {
        auto it = declared.find(w.from.id);
        if (it == declared.end()) return fail(w.from.tok, "n" + std::to_string(w.from.id) + " names no node of this Blueprint");
        from = it->second;
      }
      const Made& f = made[static_cast<std::size_t>(from)];
      const std::string fname = node_name(f.def->type);
      const std::string nid = "n" + std::to_string(w.from.id);
      if (w.from.node < 0 && w.from.call != f.pure)
        return fail(w.from.tok, f.pure ? nid + " is a value with a name: " + nid + "()" : nid + " is what a step gave: " + nid + ".<output> (no brackets)");
      const PinDef* out_pin = nullptr;
      std::string outs;
      int count = 0;
      for (const PinDef& pd : f.out) {
        if (pd.type == PinType::exec) continue;
        ++count;
        outs += (outs.empty() ? "" : ", ") + pd.id;
        if (w.from.pin.empty() ? count == 1 : pd.id == w.from.pin) out_pin = &pd;
      }
      if (w.from.pin.empty() && count != 1) return fail(w.from.tok, fname + (count == 0 ? " gives nothing to read" : " gives several values: say which one (." + outs + ")"));
      if (!out_pin) return fail(w.from.tok, fname + " has no output \"" + w.from.pin + "\" (" + outs + ")");
      if (f.pure) {
        // (one way to write each read: a function's value names its result, a value with one output does not)
        const bool fn_value = f.def->type == "func.pure", fields = f.def->type == "struct.break";
        if (fn_value && w.from.pin.empty()) return fail(w.from.tok, "which result: " + f.node.param("function") + "(...)." + out_pin->id);
        if (fields && w.from.pin.empty()) return fail(w.from.tok, "which field: struct_break<" + f.node.param("struct") + ">(...)." + out_pin->id);
        if (!fn_value && !fields && count == 1 && !w.from.pin.empty()) return fail(w.from.tok, fname + " gives one value: no ." + w.from.pin);
      }
      const PinDef* in = nullptr;
      for (const PinDef& pd : to.in) if (pd.id == w.in) in = &pd;
      if (!in) continue;
      const TypeRef to_type{in->type, in->of}, from_type{out_pin->type, out_pin->of};
      const std::string need = cpp_type(TypeRef{to_type.type, to_type.of == kAnyWidth ? std::string() : to_type.of}), have = cpp_type(from_type);
      // (a value of the input's type, and nothing else - no wire converts; an input that reads a list of whole numbers of
      // any type takes each as it is: kAnyWidth)
      const bool same = from_type == to_type || (to_type.of == kAnyWidth && fits(from_type, to_type)) ||
                        (element_of(to_type.type) == PinType::object && from_type.type == to_type.type && fits(from_type, to_type));   // (an object where one of a class it derives from goes, as in C++)
      if (w.from.cast) {
        if (w.from.to != in->type) return fail(w.from.tok, "this input is " + need + (same ? ", and so is the value: no kern::to" : ": kern::to<" + need + ">(...)"));
        if (same) return fail(w.from.tok, "the value is " + (from_type == to_type ? need : "an Int") + " already: no kern::to");
        if (!fits(from_type, to_type)) return fail(w.from.tok, "a " + have + " cannot become a " + need);
      } else if (!same) {
        if (is_number(from_type.type) && is_number(to_type.type))
          return fail(w.from.tok, "this is " + have + ", the input is " + need + ": no wire converts a number - the conversion is a node, num_cast<" + need + ", " + have + ">(...)");
        return fail(w.from.tok, "this is " + have + ", the input is " + need + ": the two do not convert");
      }
      g.links.push_back({f.node.id, out_pin->id, to.node.id, in->id});
    }
    for (const ExecWire& w : exec_wires) {
      int to = w.to;
      if (to < 0) {
        auto it = declared.find(w.to_id);
        if (it == declared.end()) return fail(w.tok, "go" + std::to_string(w.to_id) + " names no step of this Blueprint");
        to = it->second;
      }
      const Made& t = made[static_cast<std::size_t>(to)];
      const std::vector<std::string> ins = exec_pins(to, true);
      if (ins.empty()) return fail(w.tok, node_name(t.def->type) + " has no exec input: nothing can lead to it");
      const std::string in = w.in.empty() ? ins.front() : w.in;
      if (std::find(ins.begin(), ins.end(), in) == ins.end()) return fail(w.tok, node_name(t.def->type) + " has no exec input \"" + in + "\"");
      g.links.push_back({made[static_cast<std::size_t>(w.from)].node.id, w.out, t.node.id, in});
    }
    // The graph: nodes by id, wires in one order.
    std::vector<const Made*> sorted;
    for (const Made& m : made) sorted.push_back(&m);
    std::sort(sorted.begin(), sorted.end(), [](const Made* a, const Made* b) { return a->node.id < b->node.id; });
    for (const Made* m : sorted) g.nodes.push_back(m->node);
    std::sort(g.links.begin(), g.links.end(), [](const Link& a, const Link& b) { return std::tie(a.from, a.out, a.to, a.in) < std::tie(b.from, b.out, b.to, b.in); });
    g.links.erase(std::unique(g.links.begin(), g.links.end()), g.links.end());
    u32 top = 0;
    for (const Node& node : g.nodes) top = std::max(top, node.id);
    if (g.next_id <= top || g.next_id < above_ids()) return fail(toks.size() - 1, "next_id(" + std::to_string(g.next_id) + ") is not above every id in use");
    return true;
  }

  /// The graph can be written again, and the text declares what its C++ needs.
  bool checked() {
    Shape shape(g, lib);
    if (!shape.build()) {
      std::size_t tok = toks.size() - 1;
      for (const Made& m : made) if (m.node.id == shape.error_node) tok = m.tok;
      return fail(tok, shape.error);
    }
    {
      // std::move(value) stands where the value is needed by nothing again - where the text of
      // this graph has it (Writer::hands_over). Anywhere else C++ would leave a place empty
      // that the Blueprint still reads.
      const char* const why = "std::move hands over a value nothing needs again: a local variable or an input by value of the function where it is read for the last time; "
                              "or what the step right before gave, read here alone. This value is needed again (or is none of them): write it without std::move";
      Writer w(shape);
      std::vector<std::size_t> bound;
      for (const DataWire& wire : data_wires) {
        if (!wire.from.moved) continue;
        bound.push_back(wire.from.moved - 1);
        const u32 id = made[static_cast<std::size_t>(wire.to)].node.id;
        int x = -1, k = -1;
        for (std::size_t i = 0; i < shape.n.size(); ++i)
          if (shape.n[i].node->id == id) x = static_cast<int>(i);
        for (std::size_t i = 0; x >= 0 && i < shape.at(x).in.size(); ++i)
          if (shape.at(x).in[i].id == wire.in) k = static_cast<int>(i);
        if (x < 0 || k < 0 || !w.hands_over(x, k)) return fail(wire.from.moved - 1, why);
      }
      for (std::size_t tok : moves)
        if (std::find(bound.begin(), bound.end(), tok) == bound.end()) return fail(tok, why);
    }
    for (const Info& x : shape.n) {
      const u32 id = x.node->id;
      const int index = declared[id];
      const Made& m = made[static_cast<std::size_t>(index)];
      const std::string nid = "n" + std::to_string(id);
      auto decl = members.find(id);
      if (x.event && x.member && !published.count(index)) {
        std::string names;
        for (int k : x.data_out) names += (names.empty() ? "" : ", ") + x.out[static_cast<std::size_t>(k)].id;
        return fail(m.tok, "its values are read outside its own method: the method begins with " + nid + " = {" + names + "};");
      }
      if (!x.kept() && decl == members.end()) continue;
      const std::string want = Writer::member_text(x, g);
      const std::string fn = x.local_in >= 0 ? shape.at(x.local_in).node->param("function") : std::string();
      if (decl == members.end()) return fail(m.tok, nid + " is not declared: " + want + (fn.empty() ? "" : " (at the top of the body of " + fn + ")"));
      const MemberDecl& d = decl->second;
      // (one that is the call's own may also be a member of the class, as texts had it before: the same Blueprint)
      if (!d.local.empty() && d.local != fn)
        return fail(d.tok, nid + (fn.empty() ? " is read outside the path of " + d.local + " after it, or where it may not have run in this call: it is a member of the class - " + want
                                              : " belongs to the function " + fn + ": " + want + " at the top of its body"));
      bool same = d.memory == (x.def->memory && !x.event) && d.result == (x.def->type == "func.call");
      if (d.result) same = same && d.result_of == x.node->param("function");
      else {
        const std::vector<int> held = Writer::member_fields(x);
        same = same && d.fields.size() == held.size();
        for (std::size_t k = 0; same && k < d.fields.size(); ++k) {
          const PinDef& pd = x.out[static_cast<std::size_t>(held[k])];
          same = d.fields[k].first == pd.id && d.fields[k].second == TypeRef{pd.type, pd.of};
          // (the place a node of the engine binds is declared as its place, and nothing else is)
          const EngineFunction* f = engine_function(x.def->type);
          std::string place = f && f->place && pd.id == f->outputs[0].id ? x.def->type : std::string();
          std::replace(place.begin(), place.end(), '.', '_');
          same = same && (k < d.places.size() ? d.places[k] : std::string()) == place;
        }
      }
      if (!same) return fail(d.tok, nid + " is " + node_name(x.def->type) + ": " + want);
    }
    for (const auto& [id, d] : members)
      if (!shape.index.count(id)) return fail(d.tok, "n" + std::to_string(id) + " names no node of this Blueprint");
    return true;
  }
};

// ---------------------------------------------------------------------------
// the same Blueprint

/// A graph as lines that are equal exactly when two graphs are the same Blueprint.
std::vector<std::pair<std::string, std::string>> described(const Graph& g, const Library& lib) {
  std::vector<std::pair<std::string, std::string>> r;
  auto add = [&](std::string key, std::string value) { r.push_back({std::move(key), std::move(value)}); };
  add("the number of enums", std::to_string(g.enums.size()));
  for (std::size_t i = 0; i < g.enums.size(); ++i) {
    std::string values;
    for (const std::string& v : g.enums[i].values) values += (values.empty() ? "" : ", ") + v;
    add("enum " + std::to_string(i + 1), g.enums[i].name + " { " + values + " }");
    add("the description of enum " + std::to_string(i + 1), g.enums[i].help);
  }
  add("the number of structs", std::to_string(g.structs.size()));
  for (std::size_t i = 0; i < g.structs.size(); ++i) {
    std::string fields;
    for (const StructField& f : g.structs[i].fields) fields += cpp_type(f.type) + " " + f.name + " = " + literal(Value::from_json(f.value, f.type, g), f.type, g) + "; ";
    add("struct " + std::to_string(i + 1), g.structs[i].name + " { " + fields + "}");
    add("the description of struct " + std::to_string(i + 1), g.structs[i].help);
  }
  add("the number of variables", std::to_string(g.variables.size()));
  for (std::size_t i = 0; i < g.variables.size(); ++i) {
    const Variable& v = g.variables[i];
    add("variable " + std::to_string(i + 1), cpp_type(declared(v)) + " " + v.name + " = " + literal(Value::from_json(v.value, declared(v), g), declared(v), g));
    add("the description of variable " + std::to_string(i + 1), v.help);
  }
  add("the number of functions", std::to_string(g.functions.size()));
  for (std::size_t i = 0; i < g.functions.size(); ++i) {
    const Function& f = g.functions[i];
    std::string sig = f.name + (f.pure ? " (pure)" : "") + (f.external ? " (of another Blueprint)" : "") + " (";
    for (const FunctionPin& p : f.inputs) sig += cpp_type(declared(p)) + " " + p.name + " = " + literal(Value::from_json(p.value, declared(p), g), declared(p), g) + "; ";
    sig += ") -> (";
    for (const FunctionPin& p : f.outputs) sig += cpp_type(declared(p)) + " " + p.name + " = " + literal(Value::from_json(p.value, declared(p), g), declared(p), g) + "; ";
    sig += ")";
    if (!f.locals.empty()) sig += " with the local variables (";
    for (const FunctionPin& p : f.locals) sig += cpp_type(declared(p)) + " " + p.name + " = " + literal(Value::from_json(p.value, declared(p), g), declared(p), g) + "; ";
    add("function " + std::to_string(i + 1), sig + (f.locals.empty() ? "" : ")"));
    add("the description of function " + std::to_string(i + 1), f.help);
  }
  add("the number of state machines", std::to_string(g.machines.size()));
  for (std::size_t i = 0; i < g.machines.size(); ++i) {
    const StateMachine& m = g.machines[i];
    const std::string key = "state machine " + std::to_string(i + 1);
    add(key, std::to_string(m.id) + " " + text_literal(m.name));
    std::string states, transitions;
    for (const State& st : m.states) states += std::to_string(st.id) + " " + text_literal(st.name) + " at " + place(st.x) + ", " + place(st.y) + (st.initial ? " initial; " : "; ");
    for (const Transition& t : m.transitions) {
      transitions += std::to_string(t.id) + ": " + std::to_string(t.from) + " -> " + std::to_string(t.to) + " " + trigger_kind_name(t.trigger) + " ";
      if (t.trigger == TriggerKind::event) transitions += text_literal(t.event);
      if (t.trigger == TriggerKind::timer) transitions += f32_text(t.seconds);
      if (t.trigger == TriggerKind::condition) transitions += text_literal(t.variable);
      transitions += " " + text_literal(t.label) + "; ";
    }
    add("the states of " + key, states);
    add("the transitions of " + key, transitions);
  }
  add("the number of comment boxes", std::to_string(g.comments.size()));
  for (std::size_t i = 0; i < g.comments.size(); ++i) {
    const CommentBox& c = g.comments[i];
    char color[16];
    std::snprintf(color, sizeof color, "%06x", c.color & 0xffffffu);
    add("comment box " + std::to_string(i + 1), std::to_string(c.id) + " at " + place(c.x) + ", " + place(c.y) + " size " + place(c.w) + ", " + place(c.h) + " " + text_literal(c.text) + " " + color);
  }
  add("the next id", std::to_string(g.next_id));
  add("the number of nodes", std::to_string(g.nodes.size()));
  std::vector<const Node*> nodes;
  for (const Node& n : g.nodes) nodes.push_back(&n);
  std::sort(nodes.begin(), nodes.end(), [](const Node* a, const Node* b) { return a->id < b->id; });
  std::map<std::pair<u32, std::string>, std::string> into, out_of;  // (node, pin) -> the wire's other end
  for (const Link& l : g.links) {
    std::string& a = into[{l.to, l.in}];
    a += (a.empty() ? "" : " and ") + std::string("node ") + std::to_string(l.from) + "." + l.out;
    std::string& b = out_of[{l.from, l.out}];
    b += (b.empty() ? "" : " and ") + std::string("node ") + std::to_string(l.to) + "." + l.in;
  }
  for (const Node* n : nodes) {
    const std::string key = "node " + std::to_string(n->id);
    const NodeDef* def = lib.find(n->type);
    add("the type of " + key, n->type);
    add("the place of " + key, place(n->x) + ", " + place(n->y));
    add("the comment on " + key, n->comment);
    if (!def) {
      Graph one;
      one.nodes.push_back(*n);
      add("the content of " + key, json::stringify(graph_to_json(one)));
      continue;
    }
    for (const ParamDef& p : def->params) {
      std::string v = n->param(p.key, p.def);
      if (n->type == "math.formula" && p.key == "formula") {
        const std::string types = n->param("types", "f32 f32");
        if (const Formula& f = Formula::cached(v, types); f.ok()) v = f.text();
      }
      add("the setting \"" + p.key + "\" of " + key, v);
    }
    std::vector<PinDef> in, out;
    lib.pins(*n, g, in, out);
    for (const PinDef& p : in) {
      if (p.type == PinType::exec) continue;  // (exec wires: told from where they leave)
      auto wire = into.find({n->id, p.id});
      if (wire != into.end()) add("the input \"" + p.id + "\" of " + key, "from " + wire->second);
      else {
        const json::Value* typed = n->value(p.id);
        add("the input \"" + p.id + "\" of " + key, literal(Value::from_json(typed ? *typed : p.def, p.type, g, p.of), p.of, g));
      }
    }
    for (const PinDef& p : out) {
      if (p.type != PinType::exec) continue;
      auto wire = out_of.find({n->id, p.id});
      add("the exec output \"" + p.id + "\" of " + key, wire == out_of.end() ? std::string("nothing") : "to " + wire->second);
    }
  }
  return r;
}

}  // namespace

bool cpp_name_ok(std::string_view name) {
  if (name.empty() || name.size() > 64 || !is_start(name[0])) return false;
  for (char c : name) if (!is_part(c)) return false;
  if (cpp_keyword(name)) return false;
  for (const char* k : kOwnWords) if (name == k) return false;
  if (name.substr(0, 5) == "kern_" || name.substr(0, 5) == "KERN_") return false;
  if (name.find("__") != std::string_view::npos || (name[0] == '_' && name.size() > 1 && name[1] >= 'A' && name[1] <= 'Z')) return false;  // (reserved by C++)
  for (std::string_view prefix : {"n", "go", "on", "it", "machine"}) {
    // n12 and the like (with leading zeros too, so that no name comes close)
    if (name.size() > prefix.size() && name.substr(0, prefix.size()) == prefix && std::all_of(name.begin() + static_cast<std::ptrdiff_t>(prefix.size()), name.end(), is_digit)) return false;
  }
  return true;
}

std::string cpp_class_name(std::string_view owner, const Graph& g) {
  std::string base;
  bool upper = false;
  for (char ch : owner) {
    if (!is_part(ch)) { upper = !base.empty(); continue; }
    base += upper ? static_cast<char>(std::toupper(static_cast<unsigned char>(ch))) : ch;
    upper = false;
  }
  while (base.find("__") != std::string::npos) base.erase(base.find("__"), 1);
  if (base.empty() || is_digit(base[0])) base = "Blueprint" + base;
  auto inside = [&](const std::string& name) {
    for (const Variable& v : g.variables) if (v.name == name) return true;
    for (const Function& f : g.functions) if (f.name == name || f.name + "Result" == name) return true;
    return g.enumeration(name) || g.structure(name);
  };
  std::string name = base;
  for (int k = 1; !cpp_name_ok(name) || inside(name); ++k) name = base + "Blueprint" + (k == 1 ? std::string() : std::to_string(k));
  return name;
}

std::vector<std::pair<std::string, std::string>> cpp_names(Graph& g, const Library& lib) {
  std::vector<std::pair<std::string, std::string>> renamed;
  std::set<std::string> node_names, event_outs, taken;
  for (const auto& d : lib.all()) node_names.insert(node_name(d->type));
  for (const Node& n : g.nodes) {
    const NodeDef* def = lib.find(n.type);
    if (!def || def->kind != NodeKind::event || def->type == "func.entry") continue;
    std::vector<PinDef> in, out;
    lib.pins(n, g, in, out);
    for (const PinDef& p : out) if (p.type != PinType::exec) event_outs.insert(p.id);
  }
  auto fine = [&](const std::string& name) { return cpp_name_ok(name) && !node_names.count(name) && !event_outs.count(name); };
  // "Ball Seen" -> BallSeen, "max-speed" -> maxSpeed, "2nd" -> Var2nd, "Text" -> TextValue, "value" (an event's output) -> Value
  auto better = [&](const std::string& name) {
    std::string r;
    bool upper = false;
    for (char ch : name) {
      if (!is_part(ch)) { upper = !r.empty(); continue; }
      r += upper ? static_cast<char>(std::toupper(static_cast<unsigned char>(ch))) : ch;
      upper = false;
    }
    while (r.find("__") != std::string::npos) r.erase(r.find("__"), 1);
    if (r.empty() || is_digit(r[0])) r = "Var" + r;
    if (!fine(r) && r[0] >= 'a' && r[0] <= 'z') r[0] = static_cast<char>(r[0] - 'a' + 'A');
    if (!fine(r)) r += "Value";
    return r;
  };
  auto unique = [](std::string name, const std::function<bool(const std::string&)>& is_taken) {
    const std::string base = name;
    for (int i = 2; is_taken(name); ++i) name = base + std::to_string(i);
    return name;
  };
  // Names that are fine stay; then the others get names nobody has. A function also takes
  // <Function>Result.
  std::vector<std::string> fn_names(g.functions.size()), var_names(g.variables.size());
  for (std::size_t i = 0; i < g.functions.size(); ++i) {
    const std::string& name = g.functions[i].name;
    if (!g.functions[i].from.empty()) {  // (a function of a library has the name its library gives it)
      fn_names[i] = name;
      continue;
    }
    if (!fine(name) || taken.count(name) || taken.count(name + "Result")) continue;
    fn_names[i] = name;
    taken.insert(name);
    taken.insert(name + "Result");
  }
  for (std::size_t i = 0; i < g.variables.size(); ++i) {
    const std::string& name = g.variables[i].name;
    if (!fine(name) || taken.count(name)) continue;
    var_names[i] = name;
    taken.insert(name);
  }
  for (std::size_t i = 0; i < g.functions.size(); ++i) {
    if (!fn_names[i].empty()) continue;
    fn_names[i] = unique(better(g.functions[i].name), [&](const std::string& x) { return taken.count(x) || taken.count(x + "Result"); });
    taken.insert(fn_names[i]);
    taken.insert(fn_names[i] + "Result");
  }
  for (std::size_t i = 0; i < g.variables.size(); ++i) {
    if (!var_names[i].empty()) continue;
    var_names[i] = unique(better(g.variables[i].name), [&](const std::string& x) { return taken.count(x) != 0; });
    taken.insert(var_names[i]);
  }
  auto set_params = [&](ParamDef::Kind kind, const std::string& from, const std::string& to) {
    for (Node& n : g.nodes) {
      const NodeDef* def = lib.find(n.type);
      if (!def) continue;
      // (a node that names a function's local variable does not name the Blueprint's variable)
      if (kind == ParamDef::Kind::variable && !n.param("scope").empty()) continue;
      for (const ParamDef& p : def->params)
        if (p.kind == kind && n.param(p.key, p.def) == from) n.set_param(p.key, to);
    }
  };
  for (std::size_t i = 0; i < g.variables.size(); ++i) {
    const std::string from = g.variables[i].name, to = var_names[i];
    if (from == to) continue;
    // (uses first: two variables never swap names here, a new name is one nobody has)
    set_params(ParamDef::Kind::variable, from, to);
    for (StateMachine& m : g.machines)
      for (Transition& t : m.transitions)
        if (t.variable == from) t.variable = to;
    g.variables[i].name = to;
    renamed.push_back({from, to});
  }
  for (std::size_t i = 0; i < g.functions.size(); ++i) {
    Function& f = g.functions[i];
    const std::string from = f.name, to = fn_names[i];
    if (from != to) {
      set_params(ParamDef::Kind::function, from, to);
      set_params(ParamDef::Kind::scope, from, to);
      f.name = to;
      renamed.push_back({from, to});
    }
    for (bool inputs : {true, false}) {
      std::vector<FunctionPin>& pins = inputs ? f.inputs : f.outputs;
      std::set<std::string> used;
      for (FunctionPin& p : pins) {
        const std::string old = p.name;
        const bool ok = cpp_name_ok(old) && !node_names.count(old) && old != "exec" && old != "then";
        // (a function held from a library has the library's pins: they are named there, among the library's names - an input of
        // its that has the name of one of THIS Blueprint's variables stays as it is, as the reader lets it ("has the name of a
        // variable or a function" is asked of a Blueprint's own functions). Renamed here, the Blueprint held another function
        // than its library has: link() refused it as stale, and the Blueprint ran in the interpreter instead of as its class.)
        const std::string name = unique(ok ? old : better(old), [&](const std::string& x) { return used.count(x) || (inputs && f.from.empty() && taken.count(x)); });
        used.insert(name);
        if (name == old) continue;
        // the pin on the function's nodes: the entry gives the inputs, the Return takes the outputs, the calls both
        for (Node& n : g.nodes) {
          if (n.param("function") != f.name) continue;
          const bool is_input_there = inputs ? n.type == "func.call" || n.type == "func.pure" : n.type == "func.return";
          const bool is_output_there = inputs ? n.type == "func.entry" : n.type == "func.call" || n.type == "func.pure";
          if (is_input_there) {
            for (auto& v : n.values) if (v.first == old) v.first = name;
            for (Link& l : g.links) if (l.to == n.id && l.in == old) l.in = name;
          }
          if (is_output_there)
            for (Link& l : g.links) if (l.from == n.id && l.out == old) l.out = name;
        }
        p.name = name;
        renamed.push_back({f.name + "." + old, f.name + "." + name});
      }
    }
  }
  return renamed;
}

std::string cpp_problem(const Graph& g, u32* node, const Library& lib) {
  Shape shape(g, lib);
  if (!shape.build()) {
    if (node) *node = shape.error_node;
    return shape.error;
  }
  // (a const reference is read where C++ names it: as the text stands - written, to see where that is)
  bool refs = false;
  for (const Function& f : g.functions)
    for (const FunctionPin& l : f.locals) refs = refs || l.ref;
  if (!refs) return {};
  Writer w(shape);
  w.write("Blueprint", false);
  if (node) *node = w.ref_error_node;
  return w.ref_error;
}

bool native_ready(const Graph& g, std::string* why, const Library& lib) {
  auto no = [&](std::string text) {
    if (why) *why = std::move(text);
    return false;
  };
  for (const Issue& i : check(g, lib))  // (a Blueprint that compiles: its rules as C++ are part of that)
    if (i.error) return no(i.text);
  // The nodes blueprint.h has a function for say so (NodeDef::native; the native tests compile a
  // Blueprint with each of them).
  for (const Node& node : g.nodes) {
    const NodeDef* def = lib.find(node.type);
    if (!def || !def->native) return no(lib.title(node) + " (node " + std::to_string(node.id) + ") is not yet a function of blueprint.h");
  }
  return true;
}

bool native_glue(const Graph& g, const std::string& name, std::string& out, std::string* error, const Library& lib, std::string_view space, const Blueprints& all,
                 bool held_only, bool jobs) {
  // (the class from anywhere: ::Name, or ::space::Name)
  const std::string rooted = "::" + (space.empty() ? std::string() : std::string(space) + "::") + name;
  std::string why;
  if (!native_ready(g, &why, lib)) {
    if (error) *error = why;
    return false;
  }
  auto builtin = [](PinType t) -> std::string {
    // (a number: the C++ type itself - kern::f32 ...)
    if (t == PinType::boolean) return "bool";
    // (a number of the class: a place of the language - kern::logic::num::Typed<kern::f32>, what the class names f32)
    if (is_number(t)) return "kern::logic::num::Typed<kern::" + std::string(pin_type_name(t)) + ">";
    if (t == PinType::boolean_list) return "kern::List<bool>";
    if (is_list(t) && is_number(element_of(t))) return "kern::List<kern::logic::num::Typed<kern::" + std::string(pin_type_name(element_of(t))) + ">>";
    switch (t) {
      case PinType::vector: return "kern::Vec3";
      case PinType::vector2: return "kern::Vec2";
      case PinType::text: return "kern::logic::Text";
      case PinType::vector_list: return "kern::List<kern::Vec3>";
      case PinType::vector2_list: return "kern::List<kern::Vec2>";
      case PinType::text_list: return "kern::List<kern::logic::Text>";
      case PinType::actor: return "kern::logic::ActorHandle";
      case PinType::actor_list: return "kern::List<kern::logic::ActorHandle>";
      default: return "kern::logic::ActorHandle";
    }
  };
  // (an enum and a struct are the class's own: <Class>::Mode)
  // (`owner`: how the class is named where the type is written - by its name in its namespace, from anywhere `rooted`)
  std::function<std::string(PinType, const std::string&, const std::string&)> type_in = [&](PinType t, const std::string& of, const std::string& owner) -> std::string {
    auto inner = [&](const TypeRef& x) { return type_in(x.type, x.of, owner); };
    if (t == PinType::map) return "kern::logic::Map<" + inner(key_type({t, of})) + ", " + inner(value_type({t, of})) + ">";
    if (t == PinType::set) return "kern::logic::Set<" + inner(key_type({t, of})) + ">";
    if (t == PinType::object) return "kern::logic::Object<" + engine_class_cpp(of) + ">";  // (kern::logic::Object<kern::App>)
    if (t == PinType::object_list) return "kern::List<kern::logic::Object<" + engine_class_cpp(of) + ">>";
    if (t == PinType::callback) {  // (kern::logic::Callback<kern::f64(kern::f64, kern::f64)>)
      const TypeRef r = callback_result({t, of});
      std::string c = "kern::logic::Callback<" + (r.type == PinType::exec ? std::string("void") : inner(r)) + "(";
      const std::vector<TypeRef> in = callback_inputs({t, of});
      for (std::size_t k = 0; k < in.size(); ++k) c += (k ? ", " : "") + inner(in[k]);
      // (a Callback is called with the numbers themselves - the engine calls it: kern::f64, not the class's place)
      for (std::size_t at; (at = c.find("kern::logic::num::Typed<")) != std::string::npos;) {
        const std::size_t end = c.find('>', at);
        c = c.substr(0, at) + c.substr(at + 24, end - at - 24) + c.substr(end + 1);
      }
      return c + ")>";
    }
    if (element_of(t) != PinType::enumeration && element_of(t) != PinType::structure) return builtin(t);
    return is_list(t) ? "kern::List<" + owner + "::" + of + ">" : owner + "::" + of;
  };
  auto type = [&](PinType t, const std::string& of) { return type_in(t, of, name); };
  // (the notation's literal, outside the class: with the types' own names)
  std::function<std::string(const Value&, const std::string&)> spelled = [&](const Value& v, const std::string& of) -> std::string {
    if (v.type == PinType::enumeration) return name + "::" + literal(v, of, g);
    if (v.type == PinType::structure) {
      const StructType* s = g.structure(of);
      std::string r = name + "::" + of + "{";
      for (std::size_t k = 0; s && k < s->fields.size(); ++k) r += (k ? ", " : "") + spelled(field_of(v, *s, k, g), s->fields[k].type.of);
      return r + "}";
    }
    if (is_keyed(v.type)) {
      const TypeRef t{v.type, of}, key = key_type(t), val = v.type == PinType::map ? value_type(t) : TypeRef{};
      std::string r = type(v.type, of) + "{";
      for (std::size_t k = 0, n = v.size(); k < n; ++k) {
        const std::string kt = spelled(key_value(v.keyed().key_at(k), key.type), key.of);
        r += (k ? ", " : "") + (v.type == PinType::map ? "{" + kt + ", " + spelled(v.keyed().value_at(k), val.of) + "}" : kt);
      }
      return r + "}";
    }
    if (v.type == PinType::object) return type(v.type, of) + "{}";  // (no object: the one a text writes out)
    const std::string text = literal(v);
    if (v.type == PinType::vector) return "kern::Vec3" + text.substr(6);
    if (v.type == PinType::vector2) return "kern::Vec2" + text.substr(7);
    if (v.type == PinType::actor) return "kern::logic::ActorHandle" + text.substr(5);
    if (!is_list(v.type)) return text;
    std::string r = type(v.type, of) + "{";
    for (std::size_t k = 0, n = v.size(); k < n; ++k) r += (k ? ", " : "") + spelled(v.item(k), of);
    return r + "}";
  };
  auto value = [&](const json::Value& j, PinType t, const std::string& of) { return spelled(Value::from_json(j, t, g, of), of); };
  // How a struct of the class is held as a value of the engine (kern::logic::Value), field by
  // field: what native_arg, to_value and native_set go through for it (nodes.h, detail::Held).
  // A value from outside that is no struct of this type is the struct's default.
  std::string structs;
  for (const StructType& st : g.structs) {
    if (!st.from.empty()) continue;  // (a struct of a library is the library's type: its glue says how it is held)
    const std::string full = rooted + "::" + st.name;
    auto held = [&](const StructField& f) -> std::string {
      if (is_keyed(f.type.type) || f.type.type == PinType::callback || f.type.type == PinType::object || f.type.type == PinType::object_list)
        return type_in(f.type.type, f.type.of, rooted);
      if (element_of(f.type.type) != PinType::enumeration && element_of(f.type.type) != PinType::structure) return builtin(f.type.type);
      return is_list(f.type.type) ? "kern::List<" + rooted + "::" + f.type.of + ">" : rooted + "::" + f.type.of;
    };
    std::string is, from, to;
    for (std::size_t k = 0; k < st.fields.size(); ++k) {
      const std::string at = "*v.field(" + std::to_string(k) + ")";
      is += " && is_value<" + held(st.fields[k]) + ">(" + at + ")";
      from += std::string(k ? ", " : "") + "from_value<" + held(st.fields[k]) + ">(" + at + ")";
      to += std::string(k ? ", " : "") + "to_value(s." + st.fields[k].name + ")";
    }
    structs += "template <> struct Held<" + full + "> {\n"
               "  static constexpr PinType type = PinType::structure;\n"
               "  static bool is(const Value& v) { return v.type == type && v.fields() == " + std::to_string(st.fields.size()) + is + "; }\n"
               "  static " + full + " from(const Value& v) {\n"
               "    if (!is(v)) return {};\n"
               "    return {" + from + "};\n"
               "  }\n"
               "  static Value to(const " + full + "& s) { return Value::structure({" + to + "}); }\n"
               "};\n";
  }
  // (how a struct of the class is held as a Value is said in kern::logic::detail: outside the class's namespace)
  if (!structs.empty())
    structs = (space.empty() ? std::string() : "}  // namespace " + std::string(space) + "\n") + "namespace kern::logic::detail {\n" + structs + "}  // namespace kern::logic::detail\n" +
              (space.empty() ? std::string() : "namespace " + std::string(space) + " {\n");
  if (held_only) {
    out = structs;
    return true;
  }
  char hash[40];
  // (registered under its key: its graph and its libraries' keys - blueprint_key, what the one graph it runs as with them
  // is made of; that graph links)
  Graph whole;
  if (!link(g, all, whole, error, &lib)) return false;
  const u64 key = blueprint_key(g, all);
  if (!key) {
    if (error) *error = "a library it uses is not there";
    return false;
  }
  std::snprintf(hash, sizeof hash, "0x%016llxull", static_cast<unsigned long long>(key));
  // The handlers of events: the runtime starts a chain at an event's node, the class has it as
  // the method on<id>; the event's values are the node's outputs.
  std::string events, running;
  Shape shape(g, lib);
  shape.build();
  for (std::size_t i = 0; i < g.nodes.size(); ++i) {
    const Node& n = g.nodes[i];
    const NodeDef* def = lib.find(n.type);
    if (def && def->latent) {
      // A node that waits: when the wait is over the runtime runs it again - <node>_resume.
      const std::string fn = node_name(def->type) + "_resume" + settings_of(*def, n, g);
      events += "      case " + std::to_string(n.id) + ": self." + fn + "(self.n" + std::to_string(n.id) + "); break;  // " + lib.title(n) + "\n";
      continue;
    }
    if (!def || def->kind != NodeKind::event || def->type == "func.entry") continue;
    std::vector<PinDef> in, outs;
    lib.pins(n, g, in, outs);
    std::string args;
    for (std::size_t o = 0; o < outs.size(); ++o) {
      if (outs[o].type == PinType::exec) continue;
      args += std::string(args.empty() ? "" : ", ") + "native_out<" + type(outs[o].type, outs[o].of) + ">(*self.kern_world.instance, " + std::to_string(n.id) + ", " + std::to_string(o) + ")";
    }
    const std::string id = std::to_string(n.id), call = "self.on" + id + "(" + args + ");";
    if (shape.at(static_cast<int>(i)).member) {
      // Its values are read outside its own body, from the member n<id>. A handler that raises
      // its own event: the inner run's values are the inner run's - the outer run has its own
      // again when that is over (as Runtime::fire does it with the node's outputs).
      running += "  int running" + id + " = 0;\n";
      events += "      case " + id + ": {  // " + lib.title(n) + "\n        const auto outer = self.n" + id + ";\n        ++running" + id + ";\n        " + call +
                "\n        if (--running" + id + " > 0) self.n" + id + " = outer;\n      } break;\n";
    } else {
      events += "      case " + id + ": " + call + " break;  // " + lib.title(n) + "\n";
    }
  }
  events = events.empty() ? std::string("    (void)node;\n") : "    switch (node) {\n" + events + "      default: break;\n    }\n";
  // What the functions hold of their parameters outside their own bodies (the members n<id> of
  // their entries): a handler that runs while the Blueprint is at work - a function raised the
  // event and is in the middle of its call - leaves them as they were (as Runtime::fire does it
  // with the entries' outputs for the other tiers).
  std::string keep, give_back;
  for (std::size_t i = 0; i < g.nodes.size(); ++i) {
    if (g.nodes[i].type != "func.entry" || !shape.at(static_cast<int>(i)).member) continue;
    const std::string id = std::to_string(g.nodes[i].id);
    keep += "    const auto outer" + id + " = self.n" + id + ";\n";
    give_back += " self.n" + id + " = outer" + id + ";";
  }
  if (!keep.empty())
    events = "    const bool at_work = self.kern_world.instance && self.kern_world.instance->chains() > 1;\n" + keep + events + "    if (at_work) {" + give_back + " }\n";
  const bool exports = std::any_of(g.functions.begin(), g.functions.end(), [](const Function& f) { return !f.exported.empty(); });
  std::string s = "// How the engine reaches the Blueprint " + name + " by name (written by logic::native_glue after its\n"
                  "// text): glue, not part of the notation - nothing to edit here.\n" +
                  structs +
                  "namespace {\n"
                  "struct " + name + "_Native final : kern::logic::NativeBlueprint {\n"
                  "  " + name + " self;\n" +
                  running +
                  "  void attach(const kern::logic::BlueprintWorld& world) override { self.kern_world = world; }\n" +
                  (exports ? "  // (it gives functions to the host under their C names: the exports below call them on the object the program\n"
                             "  // bound - kern::logic::bind_blueprint, said once, never the instance that happened to start)\n" : "") +
                  "  // (an object the program bound and that ends is bound no more: kern/logic/blueprint_class.h)\n"
                  "  ~" + name + "_Native() override { if (kern::logic::blueprint_object<" + name + "> == &self) kern::logic::unbind_blueprint<" + name + ">(); }\n" +
                  "  bool bind_class() override { return kern::logic::bind_blueprint_object<" + name + ">(self, \"" + name + "\"); }\n"
                  "  void unbind_class() override { if (kern::logic::blueprint_object<" + name + "> == &self) kern::logic::unbind_blueprint<" + name + ">(); }\n" +
                  "  void* object(const void* type) override { return type == &kern::logic::class_key<" + name + "> ? &self : nullptr; }\n"
                  "  void run(kern::u32 node, int entry) override {\n"
                  "    using kern::logic::native_out;\n    (void)entry;\n" +
                  events +
                  "  }\n"
                  "  bool call(std::string_view function, std::span<const kern::logic::Value> args, kern::logic::Results& results) override {\n"
                  "    using kern::logic::native_arg;\n    using kern::logic::to_value;\n    (void)args;\n    results.clear();\n";
  std::string kept;   // (the reference inputs of the calls by name: members - see below)
  for (const Function& f : g.functions) {
    if (f.external || !f.from.empty()) continue;  // (a function of another Blueprint, or of a library: nothing of it is here to call by name)
    // (a reference input: called by name it is a variable of the call that starts as the argument;
    // what the function made of it stands behind the outputs - Instance::call)
    // The arguments are made first, then the function runs - between the two calls of native_call,
    // so that a host can measure the function's own work (logic::native_probe) -, then what it gave
    // is handed back. An input by value is moved in: the function gets it without a copy.
    std::string call = "self." + f.name + "(", places, changed;
    bool busy = false;
    for (std::size_t k = 0; k < f.inputs.size(); ++k) {
      const std::string at = std::to_string(k);
      if (f.inputs[k].ref) {
        // (a variable of exactly the type the function takes: its reference binds to it)
        // (it stays after the call, as the interpreter's variable of the call does, until the function is called by
        // name again: what the call bound to it - a Callback it gave back - reads it there, not a place that ended)
        const std::string held = "kern::logic::NativeParam<&" + name + "::" + f.name + ", " + at + ">";
        const std::string member = "place_" + f.name + "_" + at;
        // (a call by name inside such a call of the same function - the engine calls it again from within -: its own,
        // as the interpreter keeps the outer call's variables)
        kept += "  " + held + " " + member + "{};\n";
        places += "      " + held + " inner" + at + "{};\n      auto& place" + at + " = busy_" + f.name + " ? inner" + at + " : " + member + ";\n      place" + at +
                  " = native_arg<" + held + ">(args, " + at + ", " + held + "{});\n";
        busy = true;
        if (!f.inputs[k].constant) changed += "      results.push_back(to_value(place" + at + "));\n";
      } else {
        const std::string held = type(f.inputs[k].type, f.inputs[k].of);
        places += "      " + held + " in" + at + " = native_arg<" + held + ">(args, " + at + ", " + value(f.inputs[k].value, f.inputs[k].type, f.inputs[k].of) + ");\n";
      }
      call += std::string(k ? ", " : "") + (f.inputs[k].ref ? "place" + at : "std::move(in" + at + ")");
    }
    call += ")";
    if (busy) {
      kept += "  bool busy_" + f.name + " = false;\n";
      places += "      const bool was_busy = busy_" + f.name + ";\n      busy_" + f.name + " = true;\n";
      changed += "      busy_" + f.name + " = was_busy;\n";
    }
    s += "    if (function == \"" + f.name + "\") {\n" + places + "      kern::logic::native_call(true);\n";
    if (f.outputs.empty()) {
      s += "      " + call + ";\n      kern::logic::native_call(false);\n";
    } else {
      s += "      const auto out = " + call + ";\n      kern::logic::native_call(false);\n      results = {";
      for (std::size_t k = 0; k < f.outputs.size(); ++k) s += std::string(k ? ", " : "") + "to_value(out." + f.outputs[k].name + ")";
      s += "};\n";
    }
    s += changed + "      return true;\n    }\n";
  }
  s += "    return false;\n  }\n" + kept +
       "  bool get(std::string_view variable, kern::logic::Value& out) const override {\n    (void)out;\n";
  for (const Variable& v : g.variables) s += "    if (variable == \"" + v.name + "\") { out = kern::logic::to_value(self." + v.name + "); return true; }\n";
  s += "    return false;\n  }\n"
       "  bool set(std::string_view variable, const kern::logic::Value& value) override {\n    (void)value;\n";
  for (const Variable& v : g.variables)
    if (!v.constant) s += "    if (variable == \"" + v.name + "\") { kern::logic::native_set(self." + v.name + ", value); return true; }\n";
  s += "    return false;\n  }\n};\n"
       "[[maybe_unused]] const bool " + name + "_registered =\n"
       "    (kern::logic::register_native_blueprint(" + hash + ", [] { return std::unique_ptr<kern::logic::NativeBlueprint>(new " + name + "_Native()); }), true);\n"
       "}  // namespace\n";
  // The exports (Function::exported): C functions under their names that call the function on the object of the
  // instance that runs as this class - nothing looked up by name; without one (the level has not started) they
  // give zero, an empty text, nothing.
  for (const Function& f : g.functions) {
    if (f.exported.empty()) continue;
    std::vector<std::string> words;
    std::string out_word;
    {
      std::string w;
      bool arrow = false;
      for (std::size_t i = 0; i <= f.wire.size(); ++i) {
        if (i < f.wire.size() && f.wire[i] != ' ') { w += f.wire[i]; continue; }
        if (w == "->") arrow = true;
        else if (!w.empty()) (arrow ? out_word : words.emplace_back()) = w;
        w.clear();
      }
    }
    if (words.size() != f.inputs.size()) {
      if (error) *error = "the export " + f.exported + ": its wire does not fit the function";
      return false;
    }
    std::string params, args;
    for (std::size_t k = 0; k < words.size(); ++k) {
      const std::string a = "a" + std::to_string(k);
      args += std::string(k ? ", " : "");
      // (an at is no C parameter: a pointer of C is a list and the place in it - from the host the place is 0)
      if (words[k] == "at") {
        args += type(f.inputs[k].type, f.inputs[k].of) + "{}";
        continue;
      }
      params += std::string(params.empty() ? "" : ", ");
      // (one C parameter each; a text or bytes and the len after them (after their at): the pointer and how many -
      // a text without one ends at its 0)
      const std::size_t after = k + 1 < words.size() && words[k + 1] == "at" ? k + 2 : k + 1;
      const bool counted = after < words.size() && words[after] == "len";
      const std::string n = "a" + std::to_string(after);
      if (words[k] == "text") params += "const char* " + a, args += counted ? "kern::logic::export_text_in(" + a + ", " + n + ")" : "kern::logic::export_text_in(" + a + ")";
      // (bytes are a List<u8>, floats a List<f32> - an export's input of those words has that type: one form each)
      else if (words[k] == "bytes") params += "const kern::u8* " + a, args += "kern::logic::export_bytes_in(" + a + ", " + n + ")";
      else if (words[k] == "floats") params += "const kern::f32* " + a, args += "kern::logic::export_floats_in(" + a + ", " + n + ")";
      else if (words[k] == "len") params += "kern::u32 " + a, args += "kern::logic::export_in<" + type(f.inputs[k].type, f.inputs[k].of) + ">(" + a + ")";
      else params += "kern::" + words[k] + " " + a, args += "kern::logic::export_in<" + type(f.inputs[k].type, f.inputs[k].of) + ">(" + a + ")";
    }
    // (a text or a list that goes out - bytes, floats: a piece {pointer, length}; the pointer is returned, the length
    // written where the host says - a last C parameter out_len -, both of the export's own place: kern/logic/blueprint_class.h)
    const bool listed = out_word == "bytes" || out_word == "floats";
    const bool piece = listed || out_word == "text";
    if (piece) params += std::string(params.empty() ? "" : ", ") + "kern::u32* out_len";
    const std::string ret = out_word.empty() ? "void" : out_word == "text" ? "const char*" : out_word == "bytes" ? "const kern::u8*" : out_word == "floats" ? "const kern::f32*" : "kern::" + out_word;
    const std::string none = out_word.empty() ? "return;" : piece ? std::string("{ if (out_len) *out_len = 0; return ") + (out_word == "text" ? "\"\"" : "nullptr") + "; }" : "return 0;";
    s += "KERN_EXPORT(" + f.exported + ") " + ret + " " + f.exported + "(" + params + ") {\n"
         "  " + name + "* const object = kern::logic::blueprint_object<" + name + ">;\n"
         "  if (!object) { kern::logic::export_unbound(\"" + f.exported + "\"); " + none + " }\n";
    if (out_word.empty()) s += "  object->" + f.name + "(" + args + ");\n";
    else if (piece) s += "  return kern::logic::export_" + out_word + "_out<&" + f.exported + ">(object->" + f.name + "(" + args + ")." + f.outputs[0].name + ", out_len);\n";
    else s += "  return kern::logic::export_out<kern::" + out_word + ">(object->" + f.name + "(" + args + ")." + f.outputs[0].name + ");\n";
    s += "}\n";
  }
  // The jobs (Function::job) - where the project is the program (`jobs`; a C++ program registers its own: KERN_JOB): the
  // engine's job function of each, which runs the function on an object of the class of its own (blueprint_job).
  if (jobs)
    for (const Function& f : g.functions) {
      if (f.job < 0 || f.external || !f.from.empty()) continue;
      if (std::string why; !job_ok(f, &why)) {
        if (error) *error = "the job " + f.name + ": " + why;
        return false;
      }
      s += "KERN_JOB(" + std::to_string(f.job) + "u, (kern::logic::blueprint_job<" + name + ", &" + name + "::" + f.name + ">));\n";
    }
  out = std::move(s);
  return true;
}

bool to_cpp(const Graph& g, const std::string& name, std::string& out, std::string* error, const Library& lib, bool layout) {
  Shape shape(g, lib);
  if (!shape.build()) {
    if (error) *error = shape.error;
    return false;
  }
  Writer w(shape);
  w.write(name, layout);
  if (!w.ref_error.empty()) {
    if (error) *error = w.ref_error;
    return false;
  }
  std::vector<int> once = w.order;
  std::sort(once.begin(), once.end());
  if (once.size() != g.nodes.size() || std::adjacent_find(once.begin(), once.end()) != once.end()) {
    // every node is written exactly once: anything else is a mistake of the notation itself
    if (error) *error = "the notation wrote " + std::to_string(w.order.size()) + " node(s) for " + std::to_string(g.nodes.size());
    return false;
  }
  out = std::move(w.out);
  return true;
}

bool from_cpp(std::string_view text, Graph& out, std::string* name, std::string* error, const Library& lib, const Blueprints& project) {
  const Blueprints all = with_engine(project);  // (a library of the engine is the engine's)
  Reader r(text, lib, &all);
  r.project_given = static_cast<bool>(project);
  if (!r.read()) {
    if (error) *error = r.error.empty() ? "the text is no Blueprint: the reader stopped at " + r.where() + " and did not say why" : r.error;
    return false;
  }
  out = std::move(r.g);
  if (name) *name = r.name;
  return true;
}

bool apply_cpp(std::string_view text, const Graph& before, Graph& out, std::string* error, const Library& lib, const Blueprints& project) {
  const Blueprints all = with_engine(project);  // (a library of the engine is the engine's)
  Reader r(text, lib, &all);
  r.project_given = static_cast<bool>(project);
  r.before = &before;
  if (!r.read()) {
    if (error) *error = r.error.empty() ? "the text is no Blueprint: the reader stopped at " + r.where() + " and did not say why" : r.error;
    return false;
  }
  out = std::move(r.g);
  return true;
}

bool canonical(const Graph& g, Graph& out, std::string* error, const Library& lib) {
  std::string text;
  if (!to_cpp(g, "Blueprint", text, error, lib)) return false;
  Graph read;
  if (!from_cpp(text, read, nullptr, error, lib)) return false;
  out = std::move(read);
  return true;
}

bool same_blueprint(const Graph& a, const Graph& b, std::string* difference, const Library& lib) {
  const auto da = described(a, lib), db = described(b, lib);
  for (std::size_t i = 0; i < da.size() && i < db.size(); ++i) {
    if (da[i] == db[i]) continue;
    if (difference) {
      if (da[i].first == db[i].first) *difference = da[i].first + " is \"" + da[i].second + "\" in one and \"" + db[i].second + "\" in the other";
      else *difference = "one has " + da[i].first + " (" + da[i].second + ") where the other has " + db[i].first + " (" + db[i].second + ")";
    }
    return false;
  }
  if (da.size() != db.size()) {
    if (difference) *difference = "one of them has more to it";
    return false;
  }
  return true;
}

}  // namespace kern::logic
