// Kern Logic: visual scripting in the engine, backed entirely by C++.
//
// There is no script language. A logic graph is data (nodes, links, literal
// values, variables, state machines); every node type is a C++ function in a
// registry (core flow / math / variables here, gameplay nodes in the game
// module). Graphs are checked, compiled to an index table and run by a small
// interpreter in the engine's fixed simulation steps, on the authority only
// (the standalone game or the network server). Their effects replicate like
// everything else the simulation does.
//
// Model (Unreal Blueprint semantics):
//   exec pins     white arrows: what runs next. Event nodes start a chain,
//                 action nodes continue it, flow nodes branch / loop / wait.
//   data pins     typed values. Inputs pull: pure nodes (math, getters) are
//                 evaluated on demand, outputs of action nodes keep the value
//                 they had when the node last ran. Unlinked inputs use the
//                 literal typed into the node.
//   variables     per graph instance, typed, with a default.
//   lists         a pin or a variable may hold a list of values of one type
//                 (Unreal's arrays). A list on a wire is a value like any
//                 other: what reads it has the list as it was. The steps that
//                 change a list (Add, Insert, Set Item, Remove, Clear) change
//                 a list variable; For Each goes through a list as it was
//                 when the loop started.
//   enums         a Blueprint may declare enumerations: a type of its own with named values
//                 (Mode: Closed, Opening, Open). A value of it is one of them - held as
//                 its place in the declaration, the first being 0.
//   structs       a Blueprint may declare structures: a type of its own with named, typed fields
//                 (Weapon: Name, Damage). A value of it holds a value for each field; a field
//                 is a value type, an enum, a struct declared above it, or a list of one.
//   state machines  states and transitions in the style of the
//                 digitalisierungsplanung.de state editor: a transition fires
//                 on an event, a timer, a condition variable or automatically;
//                 entering / leaving a state raises events the graph handles.
//   latent nodes  Delay, Tween, Retriggerable Delay suspend the chain and
//                 resume it from the tick, like Blueprint latent actions.
//   functions     named, with typed inputs and outputs. The body starts at the
//                 function's Function Entry node and ends at a Return node; it
//                 is called from a graph (Call Function, or as a pure node)
//                 and from C++ (Instance::call). A call runs to its end at
//                 once: after a latent node the caller is already gone.
//
// A level has one level graph; any actor can carry its own graph (its Self).
#pragma once

#include <cmath>
#include <compare>
#include <type_traits>
#include <functional>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <vector>

#include "kern/core/base.h"
#include "kern/core/map.h"
#include "kern/core/json.h"
#include "kern/math/math.h"
#include "kern/logic/numbers.h"

namespace kern::logic {

using ActorRef = u32;  // game actor id (0 = none)

/// What a pin carries: exec, a value, or a list of values of one type (after the value types, in
/// their order). `enumeration`: a value of an enum the Blueprint declares, `structure`: a value of
/// one of its structs - which one says the name beside the type (PinDef::of, Variable::of ...).
/// The numbers are the number types of C++ (kern/logic/numbers.h): bool, i8, i16, i32, i64, u8, u16, u32, u64,
/// f32, f64 - each a type of its own on a wire, in the order of num::Kind (PinType = 1 + Kind). `map`: values of
/// one type, each under a key of its own, in the order the keys came; `set`: keys in the order
/// they came - of what types says the name beside it (keyed_of).
/// `object`: an object of the engine (kern/docs/engine_object.md), Object<I> - TypeRef::of names its class or
/// interface by the rule of the engine's names in Blueprints (kern::App: "App", kern::physics::World:
/// "physics_World"); its value is an ObjectRef - a handle in the objects of one world and that world, never a number.
enum class PinType : u8 {
  exec, boolean, i8, i16, i32, i64, u8, u16, u32, u64, f32, f64, vector, vector2, text, actor, enumeration, structure, object,
  boolean_list, i8_list, i16_list, i32_list, i64_list, u8_list, u16_list, u32_list, u64_list, f32_list, f64_list,
  vector_list, vector2_list, text_list, actor_list, enumeration_list, structure_list, object_list,
  map, set,
  /// A function of a library that only the engine calls (Make Callback; TypeRef::of: its signature).
  callback, count
};
constexpr u8 kValueTypes = 18;  // boolean ... object
/// A list type, the type of a list's items (of a value: the type itself), and the list of a type.
constexpr bool is_list(PinType t) { return t >= PinType::boolean_list && t <= PinType::object_list; }
/// A map or a set: its entries are found by their keys (kern::Map, kern::Set - kern/core/map.h).
constexpr bool is_keyed(PinType t) { return t == PinType::map || t == PinType::set; }
constexpr PinType element_of(PinType t) { return is_list(t) ? static_cast<PinType>(static_cast<u8>(t) - kValueTypes) : t; }
constexpr PinType list_of(PinType t) { return t >= PinType::boolean && t <= PinType::object ? static_cast<PinType>(static_cast<u8>(t) + kValueTypes) : t; }
/// The names of the pin types, in the order of PinType.
inline constexpr std::string_view kPinTypeNames[] = {
    "exec",      "bool",     "i8",       "i16",      "i32",      "i64",     "u8",       "u16",       "u32",       "u64",         "f32",         "f64",       "vector", "vector2", "text", "actor", "enum", "struct", "object",
    "bool_list", "i8_list", "i16_list", "i32_list", "i64_list", "u8_list", "u16_list", "u32_list", "u64_list", "f32_list", "f64_list",
    "vector_list", "vector2_list", "text_list", "actor_list", "enum_list", "struct_list", "object_list",
    "map",       "set",      "callback"};
static_assert(sizeof kPinTypeNames / sizeof kPinTypeNames[0] == static_cast<std::size_t>(PinType::count));
/// "bool", "i64", "f32", "vector", "text", "actor"; a list: "f32_list" ...
const char* pin_type_name(PinType t);
/// A class of the engine as a Blueprint names it - the one rule of the engine's names (kern/docs/engine_object.md):
/// its C++ name under kern::, "::" written "_". kern::App is "App", kern::physics::World "physics_World".
std::string engine_class_name(std::string_view cpp);
/// The C++ name of a class of the engine a Blueprint names: "physics_World" is "kern::physics::World".
std::string engine_class_cpp(std::string_view name);
/// The type with that name (also "boolean", "string"). The names of the numbers are C++'s only: "int", "float",
/// "number", "int64" name none (a text that says them is of the time before the number types: an error there).
constexpr bool pin_type_from_name(std::string_view name, PinType& out) {
  for (u32 i = 0; i < static_cast<u32>(PinType::count); ++i)
    if (name == kPinTypeNames[i]) {
      out = static_cast<PinType>(i);
      return true;
    }
  if (name == "boolean") out = PinType::boolean;
  else if (name == "string") out = PinType::text;
  else return false;
  return true;
}
/// The names numbers had before they had their types (a reader says so where it meets one: an old text).
constexpr bool old_number_name(std::string_view name) {
  for (std::string_view old : {"int", "float", "number", "double", "integer", "int64", "int_list", "float_list", "int64_list", "Int", "Float", "Int64", "U8", "U16", "U32", "I8", "I16", "I32"})
    if (name == old) return true;
  return false;
}
/// The defaults of a new number where none is named (the editor's "Float" and "Int"): f32 - what the engine,
/// its graphics and its physics compute in - and i64.
inline constexpr PinType kFloat = PinType::f32;
inline constexpr PinType kInt = PinType::i64;
/// Is the type a number (bool included), a whole number (not bool), a floating one?
constexpr bool is_number(PinType t) { return t >= PinType::boolean && t <= PinType::f64; }
constexpr bool is_integer(PinType t) { return t >= PinType::i8 && t <= PinType::u64; }
constexpr bool is_floating(PinType t) { return t == PinType::f32 || t == PinType::f64; }
/// The kind of a number's type (numbers.h), and the type of a kind.
constexpr num::Kind kind_of(PinType t) { return is_number(t) ? static_cast<num::Kind>(static_cast<u8>(t) - 1) : num::Kind::count; }
constexpr PinType pin_type_of(num::Kind k) { return static_cast<PinType>(static_cast<u8>(k) + 1); }
template <num::Number T> constexpr PinType number_type() { return pin_type_of(num::kind_of<T>()); }
/// f(std::type_identity<T>{}) with the C++ type T of a number type (bool included; another type: f64's).
template <class F> constexpr decltype(auto) with_number(PinType t, F&& f) { return num::visit(kind_of(t), std::forward<F>(f)); }
/// The type a generic node's setting "Type" names (Select, Reroute): f32 when it names none.
constexpr PinType pin_type_setting(std::string_view name) {
  PinType t = kFloat;
  return pin_type_from_name(name, t) && t != PinType::exec ? t : kFloat;
}
/// The type of a list node's items its setting "Type" names: a value type, f32 when it names none.
constexpr PinType item_type_setting(std::string_view name) {
  const PinType t = pin_type_setting(name);
  return is_list(t) ? kFloat : t;
}
/// A number as a text (To Text): a whole number in decimal, a floating one the shortest decimal that gives it again
/// (std::to_chars), inf, -inf, nan; bool true / false - the same text on every machine.
std::string number_as_text(const struct Value& v);
/// Can JSON hold a value of the number type t as it is written (a whole number its type holds; any floating one)?
bool number_fits(const json::Value& j, PinType t);
/// Data that can flow from `from` into an input of type `to`: only a value of that type (no wire converts).
bool convertible(PinType from, PinType to);

/// A floating number as an i64, as numbers.h converts it (toward zero; not a number: 0; beyond: the nearer end) -
/// for C++ of the engine that needs a count or a place from a value (no wire converts).
inline i64 whole(f64 v) { return num::cast<i64>(v); }

/// The number of a world: of one collection of objects of the engine (EngineObjects::world) - of a GameWorld, of a
/// program's runtime. 0 is none. A reference to an object of the engine or (kern/docs/engine_object.md) to an actor
/// says in which world it is: looked up in another one, it names nothing - and says so.
using WorldId = u32;
/// A new number of a world: one of its own in the process, from 1 on (what EngineObjects and a host without them take).
WorldId new_world();

/// An actor as a Blueprint holds it (PinType::actor, `Actor` in its C++): its id in its world, and that world
/// (kern/docs/project.md 7). {0, 0} is none - what a variable of the type starts as. An actor comes only from its
/// world (Self, Find Actor, Spawn Actor, an event): no number becomes one; the one way to an Int is the node Id of
/// Actor. Used in another world it names nothing there - not the actor with the same id - and the node says why.
struct ActorHandle {
  ActorRef id = 0;
  WorldId world = 0;
  constexpr bool valid() const { return id != 0 && world != 0; }
  friend constexpr bool operator==(ActorHandle, ActorHandle) = default;
  /// (an order for Sort List: by world, then by id - the same in every tier)
  friend constexpr auto operator<=>(ActorHandle a, ActorHandle b) {
    if (a.world != b.world) return a.world <=> b.world;
    return a.id <=> b.id;
  }
};

/// An object of the engine as a Blueprint holds it (PinType::object, Object<I> in its C++): its handle in the
/// objects of its world, and that world. Which class it is of says its type (TypeRef::of), not the value.
/// {0, 0} is no object - what a variable of the type starts as; nothing that fails gives anything else
/// without saying why (kern/docs/engine_object.md).
struct ObjectRef {
  i64 handle = 0;
  WorldId world = 0;
  constexpr bool valid() const { return handle != 0 && world != 0; }
  friend constexpr bool operator==(ObjectRef, ObjectRef) = default;
  /// (an order for Sort List: by world, then by handle - the same in every tier)
  friend constexpr auto operator<=>(ObjectRef a, ObjectRef b) {
    if (a.world != b.world) return a.world <=> b.world;
    return a.handle <=> b.handle;
  }
};
/// An object of the engine of the class I in a Blueprint's class: Object<kern::App> (I is the engine's C++ type, a
/// tag only - nothing of it is used). Object<I>{} is none; no number becomes one (kern/docs/engine_object.md).
/// The C++ name of a type, as the compiler spells it ("kern::App") - how a Blueprint's class names the class of
/// an Object<I> it asks for (engine_class_name makes the Blueprint's name of it).
template <class T> constexpr std::string_view cpp_name_of() {
  constexpr std::string_view f = __PRETTY_FUNCTION__;  // (gcc and clang: "... [with T = kern::App; ...]" / "... [T = kern::App]")
  constexpr std::size_t at = f.find("T = ") + 4;
  constexpr std::size_t end = f.find_first_of(";]", at);
  return f.substr(at, end - at);
}
template <class I> struct Object {
  ObjectRef ref;
  constexpr Object() = default;
  constexpr explicit Object(ObjectRef r) : ref(r) {}
  /// One of a class that derives from I is one of I (a HostTransport is a Transport), as in C++.
  template <class J>
    requires(!std::is_same_v<I, J> && std::is_base_of_v<I, J>)
  constexpr Object(const Object<J>& o) : ref(o.ref) {}
  constexpr bool valid() const { return ref.valid(); }
  friend constexpr bool operator==(const Object&, const Object&) = default;
  friend constexpr auto operator<=>(const Object& a, const Object& b) { return a.ref <=> b.ref; }
};

/// The key of an entry of a map or a set, as the interpreter holds it: a whole number (Int, the
/// place of an enum's value, Bool as 0 or 1) or a text.
/// (A map holds keys of one type: a whole number or a text, never both.)
struct MapKey {
  i64 i = 0;
  std::string s;
  bool operator==(const MapKey&) const = default;
  u64 hash() const { return KeyHash<i64>{}(i) ^ KeyHash<std::string>{}(s); }
};
struct Value;
/// The entries of a map or a set value (a set's values are none).
using MapEntries = kern::Map<MapKey, Value>;

/// The items of a list value: the vector of the list's type holds them (the others are empty).
using ListItems = std::tuple<std::vector<bool>, std::vector<i8>, std::vector<i16>, std::vector<i32>, std::vector<i64>, std::vector<u8>, std::vector<u16>, std::vector<u32>, std::vector<u64>,
                             std::vector<f32>, std::vector<f64>, std::vector<Vec3>, std::vector<Vec2>, std::vector<std::string>, std::vector<ActorHandle>, std::vector<ObjectRef>>;
/// The list type whose items are T (a number type, Vec3, std::string, ActorHandle, ObjectRef).
template <class T> constexpr PinType list_type_of() = delete;
template <> constexpr PinType list_type_of<bool>() { return PinType::boolean_list; }
template <> constexpr PinType list_type_of<i8>() { return PinType::i8_list; }
template <> constexpr PinType list_type_of<i16>() { return PinType::i16_list; }
template <> constexpr PinType list_type_of<i32>() { return PinType::i32_list; }
template <> constexpr PinType list_type_of<i64>() { return PinType::i64_list; }
template <> constexpr PinType list_type_of<u8>() { return PinType::u8_list; }
template <> constexpr PinType list_type_of<u16>() { return PinType::u16_list; }
template <> constexpr PinType list_type_of<u32>() { return PinType::u32_list; }
template <> constexpr PinType list_type_of<u64>() { return PinType::u64_list; }
template <> constexpr PinType list_type_of<f32>() { return PinType::f32_list; }
template <> constexpr PinType list_type_of<f64>() { return PinType::f64_list; }
template <> constexpr PinType list_type_of<Vec3>() { return PinType::vector_list; }
template <> constexpr PinType list_type_of<Vec2>() { return PinType::vector2_list; }
template <> constexpr PinType list_type_of<std::string>() { return PinType::text_list; }
template <> constexpr PinType list_type_of<ActorHandle>() { return PinType::actor_list; }
template <> constexpr PinType list_type_of<ObjectRef>() { return PinType::object_list; }

/// What a Callback value calls: a function of a library, with the place it is bound to. Only the engine
/// calls it (logic::call_back) - a Blueprint does not call, compare or convert a Callback.
struct Callable {
  virtual ~Callable() = default;
  /// Calls the function with `args` (its inputs after the bound place, in their order); `result`
  /// gets its output. False: it is unbound now (the Blueprint it was made in has ended).
  virtual bool call(std::span<const struct Value> args, struct Value& result) const = 0;
  /// Of one a Blueprint's class made (logic::detail::NativeCallable): which one (its signature's own mark) - the class
  /// takes it back as it was. Null: one of the interpreter or the JIT.
  virtual const void* native_kind() const { return nullptr; }
};

/// A value on a data pin.
struct Value {
  PinType type = kFloat;
  bool b = false;
  /// A number (but bool): its bits as numbers.h holds them (num::bits_of - a whole number sign- or zero-extended,
  /// f32 its 32 bits, f64 its 64 bits); a value of an enum: its place; an object of the engine: its handle.
  i64 i = 0;
  Vec3 v;
  std::string s;
  ActorRef a = 0;
  /// The world of an object of the engine (PinType::object: `i` is its handle there - ObjectRef) or of an actor
  /// (PinType::actor: `a` is its id there - ActorHandle). 0 otherwise.
  WorldId world = 0;
  /// A list's items (none: an empty list). They are shared: a list on a wire is not copied, and
  /// whoever changes one (edit) changes its own.
  std::shared_ptr<const ListItems> list;
  /// A struct's fields, in the order its declaration has them; of a list of structs: the structs.
  /// Shared like a list's items. A struct that holds none (Value::zero) has every field at its
  /// declared default - what a field is, is read through the declaration (logic::field_of).
  std::shared_ptr<const std::vector<Value>> rows;
  /// A map's or a set's entries, in the order their keys came (none: it is empty). Shared like a
  /// list's items.
  std::shared_ptr<const MapEntries> entries;
  /// A Callback's function and place (none: it is unbound).
  std::shared_ptr<const Callable> call;

  static Value boolean(bool x) { Value r; r.type = PinType::boolean; r.b = x; return r; }
  /// A number of the type T (the C++ type of x: Value::of_number(0.5f) is an f32, of_number(u32{7}) a u32).
  template <num::Number T> static Value of_number(T x) {
    if constexpr (std::is_same_v<T, bool>) return boolean(x);
    else { Value r; r.type = number_type<T>(); r.i = static_cast<i64>(num::bits_of(x)); return r; }
  }
  /// A number of the type t (a number type) with these bits (num::held_bits: the type's low bits).
  static Value of_bits(PinType t, u64 bits) {
    if (t == PinType::boolean) return boolean((bits & 1u) != 0);
    Value r; r.type = t; r.i = static_cast<i64>(num::held_bits(kind_of(t), bits)); return r;
  }
  /// An i64, an f64 (shorthands of of_number for C++ of the engine; a number of another type is of_number's).
  static Value integer(i64 x) { return of_number(x); }
  static Value number(f64 x) { return of_number(x); }
  /// The number this is, as T: of a number of T itself its value; of one of another type (C++ of the engine that
  /// reads a value - no wire converts) as num::cast converts it; of anything else 0.
  template <num::Number T> T as() const;
  /// The number as the type T, converted as static_cast<T> does - what the conversion node (num.cast) gives.
  template <num::Number T> T cast_to() const;
  /// A number's bits (num::bits_of), of a bool 0 or 1.
  u64 bits() const { return type == PinType::boolean ? (b ? 1u : 0u) : static_cast<u64>(i); }
  static Value vector(Vec3 x) { Value r; r.type = PinType::vector; r.v = x; return r; }
  /// A Vector2 (held in v: its x and y, z 0).
  static Value vector2(Vec2 x) { Value r; r.type = PinType::vector2; r.v = {x.x, x.y, 0}; return r; }
  static Value text(std::string x) { Value r; r.type = PinType::text; r.s = std::move(x); return r; }
  /// An actor (none: ActorHandle{}).
  static Value actor(ActorHandle x) { Value r; r.type = PinType::actor; r.a = x.id; r.world = x.world; return r; }
  /// An object of the engine (none: ObjectRef{}).
  static Value object(ObjectRef x) { Value r; r.type = PinType::object; r.i = x.handle; r.world = x.world; return r; }
  /// What an object of the engine refers to; of a value of another type: none (no number becomes an object).
  ObjectRef as_object() const { return type == PinType::object ? ObjectRef{i, world} : ObjectRef{}; }
  /// A value of an enum: its place among the enum's values (the first is 0).
  static Value enumeration(i64 index) { Value r; r.type = PinType::enumeration; r.i = index < 0 ? 0 : index; return r; }
  /// A list of values of an enum.
  static Value enumerations(std::vector<i64> indices) {
    for (i64& index : indices) index = index < 0 ? 0 : index;
    Value r = of(std::move(indices));
    r.type = PinType::enumeration_list;
    return r;
  }
  /// A value of a struct: its fields' values, in the order of the declaration.
  static Value structure(std::vector<Value> fields) {
    Value r;
    r.type = PinType::structure;
    r.rows = std::make_shared<std::vector<Value>>(std::move(fields));
    return r;
  }
  /// A list of structs.
  static Value structures(std::vector<Value> items) {
    Value r;
    r.type = PinType::structure_list;
    if (!items.empty()) r.rows = std::make_shared<std::vector<Value>>(std::move(items));
    return r;
  }
  static Value zero(PinType t);
  /// A Callback (none: unbound).
  static Value callback(std::shared_ptr<const Callable> c) { Value r; r.type = PinType::callback; r.call = std::move(c); return r; }
  /// A list of these items (T: a number type, Vec3, std::string, ActorHandle or ObjectRef; Value: structs).
  template <class T> static Value of(std::vector<T> items) {
    if constexpr (std::is_same_v<T, Value>) {
      return structures(std::move(items));
    } else {
      Value r;
      r.type = list_type_of<T>();
      if (!items.empty()) {
        auto held = std::make_shared<ListItems>();
        std::get<std::vector<T>>(*held) = std::move(items);
        r.list = std::move(held);
      }
      return r;
    }
  }
  /// The items of a list of T - none if this is no such list.
  template <class T> const std::vector<T>& items() const {
    static const std::vector<T> none;
    if constexpr (std::is_same_v<T, Value>) return rows && type == PinType::structure_list ? *rows : none;
    else return list && holds<T>() ? std::get<std::vector<T>>(*list) : none;
  }
  /// Is this a list whose items are held as T? (A list of enum values holds them as i64, a list
  /// of structs as Value.)
  template <class T> bool holds() const {
    if constexpr (std::is_same_v<T, Value>) return type == PinType::structure_list;
    else return type == list_type_of<T>() || (std::is_same_v<T, i64> && type == PinType::enumeration_list);
  }
  /// The items of a list of T, to change them: this value's own (it becomes that list if it is
  /// none).
  template <class T> std::vector<T>& edit() {
    if constexpr (std::is_same_v<T, Value>) {
      if (type != PinType::structure_list) {
        type = PinType::structure_list;
        rows.reset();
      }
      return own_rows();
    } else {
      if (!holds<T>()) {
        type = list_type_of<T>();
        list.reset();
      }
      if (!list) list = std::make_shared<ListItems>();
      else if (list.use_count() > 1) list = std::make_shared<ListItems>(*list);  // (someone else reads these)
      return std::get<std::vector<T>>(const_cast<ListItems&>(*list));  // (made as ListItems, above and in of())
    }
  }
  /// The field of a struct at `index`, as the value holds it (null: it holds none there - the
  /// field is at its declared default).
  const Value* field(std::size_t index) const { return type == PinType::structure && rows && index < rows->size() ? &(*rows)[index] : nullptr; }
  /// How many fields a struct's value holds.
  std::size_t fields() const { return type == PinType::structure && rows ? rows->size() : 0; }
  /// The rows (a struct's fields, the structs of a list), to change them: this value's own.
  std::vector<Value>& own_rows() {
    if (!rows) rows = std::make_shared<std::vector<Value>>();
    else if (rows.use_count() > 1) rows = std::make_shared<std::vector<Value>>(*rows);  // (someone else reads these)
    return const_cast<std::vector<Value>&>(*rows);  // (made as a vector, here and in structure())
  }
  /// The entries of a map or a set (none: empty).
  const MapEntries& keyed() const;
  /// The entries of a map or a set, to change them: this value's own.
  MapEntries& own_entries();
  /// How many items a list has, how many entries a map or a set (none of these: 0).
  std::size_t size() const;
  /// A list's item as a value (beyond its end, or no list: the zero of the item's type).
  Value item(std::size_t index) const;

  bool as_bool() const;
  i64 as_int() const;
  f64 as_number() const;
  Vec3 as_vector() const;
  Vec2 as_vector2() const;
  std::string as_text() const;
  /// The actor it refers to; of a value of another type: none (no number becomes an actor).
  ActorHandle as_actor() const { return type == PinType::actor ? ActorHandle{a, world} : ActorHandle{}; }
  Value converted(PinType to) const;
  json::Value to_json() const;
  static Value from_json(const json::Value& j, PinType type);
  /// The same where the value may be a struct's (or hold one): `of` names the struct or the enum
  /// in the Blueprint `g`. A struct is an object of its fields by their names - {"Name": "Knife",
  /// "Damage": 25} -, written with every field; read, a field that is missing has its default.
  json::Value to_json(const struct Graph& g, std::string_view of) const;
  static Value from_json(const json::Value& j, PinType type, const struct Graph& g, std::string_view of);
  /// The same for what a place is declared as (TypeRef) - how a graph holds a default and a value
  /// typed into a pin. A list of a fixed length (the place, a field of a struct) has that length:
  /// read, what JSON does not say is the zero of its entries; written here, it is said up to its
  /// last entry that is not that zero (logic::said) - a buffer of 24000 zeros is []. (to_json(g, of),
  /// above, writes a value in full: every entry - what an inspector shows.)
  static Value from_json(const json::Value& j, const struct TypeRef& declared, const struct Graph& g);
  json::Value to_json(const struct Graph& g, const struct TypeRef& declared) const;
  bool operator==(const Value& o) const;
};
/// How often a number was read as another number type than its own (Value::as) - a node that takes another type than
/// its pin says, a silent conversion: the tests run every node and ask that it stays 0 (logic_no_node_takes_another_number_type).
/// A conversion is the conversion node's (Value::cast_to), nowhere else.
inline u64& numbers_read_as_another_type() {
  static u64 count = 0;
  return count;
}
template <num::Number T> T Value::cast_to() const {
  if (type == PinType::boolean) return num::cast<T>(b);
  if (!is_number(type)) return T(0);
  return num::visit(kind_of(type), [this](auto t) { return num::cast<T>(num::of_bits<typename decltype(t)::type>(static_cast<u64>(i))); });
}
template <num::Number T> T Value::as() const {
  if (is_number(type) && type != number_type<T>()) ++numbers_read_as_another_type();
  return cast_to<T>();
}

// ---------------------------------------------------------------------------
// graph data

struct Node {
  u32 id = 0;
  std::string type;                                   // registry key, e.g. "flow.branch"
  f32 x = 0, y = 0;                                   // canvas position (px)
  std::vector<std::pair<std::string, json::Value>> values;  // literals of unlinked inputs, by pin id
  std::vector<std::pair<std::string, std::string>> params;  // node settings (variable name, event name, key...)
  std::string comment;
  const json::Value* value(std::string_view pin) const;
  std::string param(std::string_view key, std::string_view fallback = {}) const;
  void set_value(std::string_view pin, json::Value v);
  void set_param(std::string_view key, std::string v);
};

struct Link {
  u32 from = 0;          // node id
  std::string out;       // output pin id
  u32 to = 0;
  std::string in;        // input pin id
  bool operator==(const Link& o) const { return from == o.from && out == o.out && to == o.to && in == o.in; }
};

struct Variable {
  std::string name;
  PinType type = kFloat;
  json::Value value;     // default
  std::string help;
  std::string of = {};   // a value of an enum or a struct (or a list of them): its name
  /// A list of a fixed length: it always has that many entries (0: a list of any length). See
  /// TypeRef::count.
  u32 count = 0;
  /// A constant: what it is, it is - read like a variable, never changed (no Set, no Add, no
  /// step that changes a list, no reference that could). In the Blueprint's C++:
  /// KERN_CONST Float Gravity = 9.81;
  bool constant = false;
  /// In the one graph a Blueprint is with its libraries (logic::link): the library this constant
  /// is of - its name there is "Library::Name". (A Blueprint's own text has none of these.)
  std::string from = {};
};

/// An enumeration a Blueprint declares: a type with named values. A value of it is held as its
/// place among them (the first is 0); in a Blueprint's C++ it is KERN_ENUM(Mode, Closed, Open).
struct EnumType {
  std::string name;
  std::vector<std::string> values;
  std::string help;
  /// A type of the project: every Blueprint of the level that has a project type of this name has
  /// it the same (the editor keeps them so; a level in which they differ does not check). Such a
  /// value means the same in every Blueprint that takes or gives it.
  bool project = false;
  /// A type of a library the Blueprint uses (Graph::uses): the name of the library that declares
  /// it. The Blueprint has the type because it uses the library - it does not declare it, and
  /// its C++ does not show it again (there it is the library's type itself, so a reference binds).
  std::string from{};
};

/// A type as pins, variables and settings name it: the pin type, and for an enum or a struct
/// which one.
struct TypeRef {
  PinType type = kFloat;
  std::string of;
  /// What a place is declared as - a variable, a field of a struct, an input, an output or a
  /// local variable of a function - can be a list of a fixed length: it always has `count`
  /// entries (0: a list of any length). In a Blueprint's C++ it is Fixed<Float, 16> - std::array:
  /// it lies where it stands, no memory is asked for. Its entries are read and set like a list's
  /// (M.m[i]); nothing changes its length (the steps that would are an error of the graph), and
  /// what is set there as a whole is cut to its length or filled up with zeros. What flows through
  /// a pin is a list: a pin has no count.
  u32 count = 0;
  bool operator==(const TypeRef&) const = default;
};
/// The longest list of a fixed length a place can be declared as.
inline constexpr u32 kLongestFixed = 65536;
/// Can what comes out of a pin of type `from` go into one of type `to`? (convertible, and two
/// enums are the same enum, two structs the same struct.)
bool fits(const TypeRef& from, const TypeRef& to);
/// A map's and a set's types (TypeRef::of beside PinType::map / set): the keys' and, of a map,
/// the values' - "int>float", "enum:Mode>struct_list:Weapon", of a set "int". A key is a Bool,
/// an Int, an Int64, an enum's value or a Text; a value is any type a variable can be but a map or a set.
TypeRef key_type(const TypeRef& keyed);
TypeRef value_type(const TypeRef& map);
/// What TypeRef::of says of a map with these keys and values (`value` null: of a set).
std::string keyed_of(const TypeRef& key, const TypeRef* value);
/// A Callback's signature (TypeRef::of beside PinType::callback): its result - none: PinType::exec - and
/// its inputs, "float(float,float)", without a result "(float)". Each is a Bool, an Int, a Float, a Vector
/// or an Int64: what C++ hands over as a value.
TypeRef callback_result(const TypeRef& callback);
std::vector<TypeRef> callback_inputs(const TypeRef& callback);
std::string callback_of(const TypeRef& result, const std::vector<TypeRef>& inputs);
constexpr bool callback_type_ok(PinType t) { return is_number(t) || t == PinType::vector; }
/// The engine calls a Callback: with `args` (the inputs of its signature), `result` its output - the zero
/// of the result's type where it is unbound or gives none. False: unbound.
bool call_back(const Value& callback, const TypeRef& type, std::span<const Value> args, Value& result);
/// The types of the Blueprint (enums and structs) a type names: itself or its items - of a map its
/// keys and its values, of a set its keys. (Each with the type it has there: Mode, Weapon_list.)
std::vector<TypeRef> types_named(const TypeRef& t);
/// The type with the enum or struct `from` called `to` wherever it names it (a map's keys, values).
TypeRef type_renamed(const TypeRef& t, const std::string& from, const std::string& to);
/// Can a map's or a set's keys be of this type?
constexpr bool key_type_ok(PinType t) { return t == PinType::boolean || is_integer(t) || t == PinType::enumeration || t == PinType::text; }
/// The key of an entry as the interpreter holds it, and back (`key`: the keys' type).
MapKey key_of(const Value& v);
Value key_value(const MapKey& k, PinType key);

/// A structure a Blueprint declares: a type with named fields, each of a type and with a default.
/// A field is a value type, an enum of the Blueprint, a struct declared above this one, or a list
/// of one of these - no struct contains itself. In a Blueprint's C++ it is
/// KERN_STRUCT(Weapon) { Text Name = ""; Float Damage = 10.0; };
struct StructField {
  std::string name;
  TypeRef type;
  json::Value value;     // default
};
struct StructType {
  static constexpr std::size_t kMaxFields = 96;
  std::string name;
  std::vector<StructField> fields;
  std::string help;
  bool project = false;  // a type of the project (see EnumType::project)
  std::string from{};    // a type of the library of that name (see EnumType::from)
  /// A type of a library (from) named only: what it is, its library has. A class's shell holds those so (class_shell) -
  /// written {"name", "from"}, and taken from the library where the program reads its project (game::from_json).
  bool by_name = false;
  /// The place of the field called `name`, or -1.
  int field(std::string_view name) const;
};
/// The same declaration: the name, and the values / the fields with their types and defaults, in
/// their order (the help text may differ).
bool same_type(const EnumType& a, const EnumType& b);
bool same_type(const StructType& a, const StructType& b);

/// A state machine in the style of the digitalisierungsplanung.de editor.
enum class TriggerKind : u8 { event, timer, condition, automatic };
const char* trigger_kind_name(TriggerKind k);

struct State {
  u32 id = 0;
  std::string name;
  f32 x = 0, y = 0;
  bool initial = false;
};

struct Transition {
  u32 id = 0;
  u32 from = 0, to = 0;  // state ids (from 0 = from any state)
  TriggerKind trigger = TriggerKind::event;
  std::string event;     // event: custom event name that switches
  f32 seconds = 1;       // timer: seconds in the from state
  std::string variable;  // condition: boolean variable that must be true
  std::string label;
};

struct StateMachine {
  u32 id = 0;
  std::string name = "State Machine";
  std::vector<State> states;
  std::vector<Transition> transitions;
  const State* find(u32 state) const;
  const State* find(std::string_view name) const;
};

/// A function of a graph (Blueprint function). Pins are named; a name is the pin's id on the
/// function's nodes (Function Entry: the inputs as outputs; Return: the outputs as inputs; the
/// call nodes: both).
struct FunctionPin {
  std::string name;
  PinType type = kFloat;
  json::Value value;     // default: an input nobody wired, an output no Return node set
  std::string of = {};   // a value of an enum or a struct (or a list of them): its name
  u32 count = 0;         // a list of a fixed length: that many entries (TypeRef::count)
  /// An input that is a reference: the call gives no value but names a place - a variable, a
  /// field or a list entry in one (logic::ref_key) -, and the function works on that place where
  /// it stands. It changes it (Car& car), or - `constant` - only reads it (const Car& car):
  /// nothing is copied in either case. In the function the input is named like a local variable
  /// (the settings "variable" and "scope" of the variable nodes); the Function Entry has no pin
  /// for it. An input by value is the value it had when the call was made.
  bool ref = false;
  bool constant = false;
};

struct Function {
  std::string name;
  std::vector<FunctionPin> inputs, outputs;
  /// Its local variables: each call starts with their defaults, and they are gone when the call
  /// is over (after a Return, at the end of its path, at a wait). In the Blueprint's C++ they are
  /// the locals at the top of the function's body. The variable nodes name one with their
  /// setting "scope" (the function); two functions may each have a local of one name.
  std::vector<FunctionPin> locals;
  bool pure = false;     // offered as a pure node (no exec pins): runs whenever an output is read
  /// A function of the interface of the engine the Blueprint implements (Graph::implements): the engine calls it, in
  /// place of the interface's own. Said, not guessed from the name: check refuses a function of an interface's name
  /// without it and one with it the interface has not. In the Blueprint's C++: KERN_OVERRIDE void update(...).
  bool overrides = false;
  /// A function of another Blueprint: this one says what it looks like (name, inputs, outputs)
  /// and calls it on an actor (Call on Actor) - it has no body here. In the Blueprint's C++:
  /// KERN_EXTERN FnResult Fn(Float x = 0.0);
  bool external = false;
  /// Of a function of another Blueprint: the name that Blueprint has it under, where this one calls it
  /// by another (empty: the same) - two actors' Blueprints with a function of one name that looks
  /// different in each: KERN_EXTERN_AS("Update") ZombiesUpdateResult Zombies_Update(...);
  std::string remote{};
  /// A function of a library the Blueprint uses (Graph::uses): the library's name. This one says
  /// what the function looks like - its name here is "Library::function", as the call writes it
  /// (Random::range(rng, 0.0, 1.0)) - and has no body: the library has it, once. Called
  /// directly, like one of the Blueprint's own; a reference input is a place of the caller.
  std::string from{};
  /// A function the program gives its host under a fixed C name - a page's script calls it on the module
  /// (KERN_EXPORT). In the Blueprint's C++: KERN_EXPORT_AS("game_hud", "i32 text -> text") game_hudResult
  /// game_hud(Int view = 0, const Text& ask = "") { ... }. `wire` says how each input and the output
  /// cross, one word each in their order - one C parameter each: i32, u32, f32, f64 (a number of that C type;
  /// a Bool as 0/1), text (an input: a pointer to its characters, up to the len after it or else to its 0;
  /// the output: a pointer to its characters, kept until the next export gives a text), bytes (an input: a
  /// pointer to u8 - a List<Int> of the bytes, as many as the len after it says), len (an Int input: the
  /// length of the text or the bytes before it, a u32).
  /// Glue the class writes (logic::native_glue): the export calls the function on the object of the
  /// instance that runs as its class (kern::logic::blueprint_object).
  std::string exported{};
  std::string wire{};
  /// A job of the engine (kern/core/jobs.h) the program gives under a fixed kind - in the Blueprint's C++:
  /// KERN_JOB_AS(7) void run_tile(List<u8>& out, List<u8> in) { ... }, what `KERN_JOB(kind, fn)` is in the program's
  /// C++. The function takes the job's input bytes and writes its output bytes (two inputs: a reference to a List<u8>,
  /// then a List<u8>; no output) and asks nothing of the world it runs in: it runs on a worker - a thread, a web worker
  /// with a module of its own - beside the program, with objects of the engine of its own call. -1: no job.
  /// Glue the class writes where the project is the program (logic::native_glue `jobs`, tools/blueprint_cpp --jobs).
  i32 job = -1;
  std::string help;
  const FunctionPin* input(std::string_view name) const;
  const FunctionPin* output(std::string_view name) const;
  const FunctionPin* local(std::string_view name) const;
  FunctionPin* local(std::string_view name);
};

/// The signature of a Callback of `f` (Make Callback): its inputs after the place its first input binds,
/// where that is a reference, and its output.
std::string callback_of(const Function& f);

/// A comment box (Blueprint "C"): a titled frame behind a group of nodes; moving it moves them.
struct CommentBox {
  u32 id = 0;
  f32 x = 0, y = 0, w = 400, h = 200;  // canvas px
  std::string text = "Comment";
  u32 color = 0;                       // 0xRRGGBB, 0 = the default grey
};

struct Graph {
  std::vector<Node> nodes;
  std::vector<Link> links;
  std::vector<Variable> variables;
  std::vector<StateMachine> machines;
  std::vector<Function> functions;
  std::vector<EnumType> enums;         // the types it declares
  std::vector<StructType> structs;     // (a struct after the structs its fields are of)
  std::vector<CommentBox> comments;    // editor only: no effect on what runs
  u32 next_id = 1;
  /// A library: a Blueprint that keeps nothing - no variables but constants, no events or state
  /// machines, and no node that keeps something between two calls. It has types and functions; the Blueprints
  /// that use it call them directly and have its types. In C++:
  /// struct Random : virtual kern::Blueprint { ... };
  bool library = false;
  /// The libraries it uses, by name. It has their types (EnumType::from, StructType::from) and
  /// calls their functions (Function::from): struct Door : virtual kern::Blueprint, virtual Random { ... };
  std::vector<std::string> uses;
  /// The interface of the engine this Blueprint is the object of, by the one rule of the engine's names
  /// (engine_class_name: kern::ShaderExtension is "ShaderExtension", kern::net::Transport "net_Transport"; empty:
  /// none) - the engine calls its functions that say they override one of the interface's (Function::overrides;
  /// kern/docs/blueprint_cpp.md, "Schnittstellen der Engine"; logic::engine_implement makes the engine's object of a
  /// running one). In C++ the type itself, the last base:
  ///   struct Water : kern::Blueprint, kern::Implements<kern::ShaderExtension> { ... KERN_OVERRIDE Text vertex() ... };
  std::string implements;
  bool uses_library(std::string_view name) const;
  bool empty() const { return nodes.empty() && variables.empty() && machines.empty() && functions.empty() && enums.empty() && structs.empty() && comments.empty(); }
  const EnumType* enumeration(std::string_view name) const;
  EnumType* enumeration(std::string_view name);
  const StructType* structure(std::string_view name) const;
  StructType* structure(std::string_view name);
  Node* find(u32 id);
  const Node* find(u32 id) const;
  const Variable* variable(std::string_view name) const;
  Variable* variable(std::string_view name);
  /// The variable a node's settings name: a variable of the Blueprint, or - with the setting
  /// "scope" - a local variable of that function. `out` holds it (a local as a Variable).
  bool variable_of(const Node& n, Variable& out) const;
  /// What a node's variable is, where its settings name one under `prefix` ("": the node's own
  /// - "variable", "scope", "path" -; "<input>.": the place a call gives the reference input of
  /// that name, logic::ref_key): a variable of the Blueprint, a local variable of the function
  /// the node stands in, or one of that function's inputs. `out` holds it.
  /// Or - the setting "bound" names a node of the engine that is a place of the engine
  /// (EngineFunction::place) - what that node bound when it ran: Root::bound, `out` of the type of its
  /// output "result" (kern/docs/blueprint_cpp.md, "Plätze der Engine").
  enum class Root : u8 { none, variable, local, reference, constant_reference, input, constant, bound };
  Root root_of(const Node& n, Variable& out, std::string_view prefix = {}) const;
  /// Can what the node names there be changed (a variable, a local variable, a reference input
  /// that is not const)?
  static bool writable(Root r) { return r == Root::variable || r == Root::local || r == Root::reference || r == Root::bound; }
  /// The place a node's settings name: its variable (variable_of) and from there the path of the
  /// setting "path" - fields and list entries (logic::path_steps). `out` holds what is there, as
  /// a Variable: its type, its default (a field's declared one, the zero of a list's entry), and
  /// as its name the place as C++ writes it ("Cars[].Speed").
  /// A node without a path names its variable. False: no such variable, or the path leads
  /// through something the variable has not - `why` then says what.
  bool place_of(const Node& n, Variable& out, std::string* why = nullptr, std::string_view prefix = {}) const;
  /// A node's path as its steps (logic::path_steps), and for every step that is a field the
  /// struct that has it (its name) - empty for a list entry, and from where the path stops
  /// leading through the variable's type. What renaming a field has to go by. False: the node
  /// names no variable, or its path is none.
  bool path_of(const Node& n, std::vector<std::string>& steps, std::vector<std::string>& owners, std::string_view prefix = {}) const;
  /// The function in whose body a node stands: the one whose Function Entry leads to it along
  /// exec wires - or to a step that reads it. Empty: none does (an event's path, nothing), or
  /// more than one. Where the places a call names are looked up (the call's setting "scope").
  std::string body_of(u32 node, const class Library& lib) const;
  /// body_of for every node at once: the function each node of a body stands in. A node that is in no body, or in the
  /// bodies of two functions, is not in the map - body_of gives "" for it. One walk over each body, where asking
  /// body_of node by node walks every body for every node.
  std::unordered_map<u32, std::string> bodies(const class Library& lib) const;
  StateMachine* machine(u32 id);
  const StateMachine* machine(std::string_view name) const;
  const Function* function(std::string_view name) const;
  Function* function(std::string_view name);
  bool operator==(const Graph& o) const;  // via JSON
};

/// The steps of a path (the setting "path" of a node that names a place): ".Wheels[].Slip" is
/// the field Wheels, a list entry (an empty step), the field Slip. False: no path.
bool path_steps(std::string_view path, std::vector<std::string>& steps);
struct EngineFunction;
/// The function of the node of the engine a node's setting "bound" names (Graph::Root::bound), if that
/// node is a place of the engine (EngineFunction::place) - `binder` gets that node; else null.
const EngineFunction* bound_function(const Graph& g, const Node& n, const Node** binder = nullptr);
/// The path its steps are (path_steps the other way round).
std::string path_text(const std::vector<std::string>& steps);
/// How many list entries a path goes through: the node has an index input for each (path_pin).
std::size_t path_indices(std::string_view path);
/// The id of the index input of a path's `k`-th list entry: "path0", "path1" ...
std::string path_pin(std::size_t k);
/// Is `id` such an input's?
bool is_path_pin(std::string_view id);
/// How a call names the place it gives a reference input (FunctionPin::ref) of the function it
/// calls: its settings "<input>.variable" and "<input>.path" - a variable or a local variable of
/// the function the call stands in (the call's setting "scope"), or one of that function's
/// inputs, and the path from it - and, for the path's list entries, its index inputs
/// "<input>.path0", "<input>.path1" ... `what`: "variable", "path", or such an index input's id.
std::string ref_key(std::string_view input, std::string_view what);

json::Value graph_to_json(const Graph& g);
/// Is a function's export (Function::exported, Function::wire) one the glue can write? False: why not.
bool export_ok(const Function& f, std::string* why = nullptr);
/// Is a function's job (Function::job) one the glue can write: a kind of the engine's jobs (0 ... 63), two inputs - a
/// reference to a List<u8> (the output bytes), then a List<u8> (the input bytes) -, no output, of the Blueprint itself?
bool job_ok(const Function& f, std::string* why = nullptr);
bool graph_from_json(const json::Value& j, Graph& out, std::string* error = nullptr);
/// The same, with the enums, structs and functions of `front` (a graph) before its own - as if its lists held them first
/// (graph_from_level_json: the engine's types and functions a Blueprint uses, in front of its own).
bool graph_from_json(const json::Value& j, const Graph* front, Graph& out, std::string* error = nullptr);

/// The value something of type `t` has when nothing else is said: the zero of a value type, the
/// empty list - and of a struct every field at its declared default.
Value zero_of(const TypeRef& t, const Graph& g);
/// A struct's value with every field at its declared default.
Value default_of(const StructType& s, const Graph& g);
/// The field at `index` of a value of the struct `s`: what the value holds there, or the field's
/// declared default.
Value field_of(const Value& v, const StructType& s, std::size_t index, const Graph& g);
/// Is `v` a value of type `t` as a Blueprint holds it: of that pin type; an enum's value one of
/// its values; a struct with a value of its type for every field; a list of such items?
bool is_value_of(const Value& v, const TypeRef& t, const Graph& g);
/// Makes a struct's value hold a value for every field (one that holds none has them at their
/// declared defaults): what changing one of its fields in place starts from.
void hold_fields(Value& v, const StructType& s, const Graph& g);
/// What comes from outside (Instance::set, the arguments of Instance::call) as a value of type
/// `t`: converted as a wire converts; an enum's value that is none of the enum's is the first; and
/// what is no struct of that type is the struct's default. A list of a fixed length
/// (TypeRef::count) has that length: cut, or filled up with the zero of its entries.
Value from_outside(const Value& v, const TypeRef& t, const Graph& g);
/// What a place declared as `t` holds when it is given `v`, a value of its pin type: `v` - with
/// every list of a fixed length in it (the place itself, the fields of its structs) at its
/// length, cut or filled up with zeros. (A Set, a Make, a call's input, a function's output.)
Value fitted(Value v, const TypeRef& t, const Graph& g);
/// How many entries of a list of a fixed length are said - in JSON and in the text of a graph:
/// up to its last entry that is not exactly the zero of its entries, bit for bit (-0.0 is said).
/// What is not said is that zero, as in C++. (No list of a fixed length: all it has.)
std::size_t said(const Value& list, const TypeRef& declared, const Graph& g);
/// Is there a list of a fixed length in what `t` declares (itself, or in a field of its struct)?
bool has_fixed(const TypeRef& t, const Graph& g);
/// The type a variable, an input, an output or a local variable is declared as.
inline TypeRef declared(const Variable& v) { return {v.type, v.of, v.count}; }
inline TypeRef declared(const FunctionPin& p) { return {p.type, p.of, p.count}; }
/// The structs `s` holds, directly or in its fields' structs (their names) - itself not among them.
std::vector<std::string> structs_in(const StructType& s, const Graph& g);

// ---------------------------------------------------------------------------
// formulas

/// A formula over named numbers of the number types, e.g. "max(a * 3u, b) + 1u" over the inputs "u32 a, u32 b" -
/// what the Formula node computes. It is the same computation as the nodes it stands for: every operation is the
/// function of numbers.h the node of that operation calls (a + b of two u32 the Add node's, going round at 2^32),
/// in the order it is written, each value in its type - no step is computed in a wider one. Its text is C++ (the
/// body of the lambda kern::formula has in a Blueprint's C++), and C++ gives it the same bits (numbers.h, Typed).
///
///   inputs       the names it reads, each of the type the node names for it ("types", in the order the names
///                first appear): a + b of a u32 a and an i64 b is an error, num_cast<i64, u32>(a) + b is not
///   numbers      0.5f an f32, 0.5 / 1e3 an f64; a whole number - 7, 7u - takes the type of what it meets
///                (a + 7 of an i64 a: an i64; 7u only an unsigned one) and must be one of it; standing alone it is
///                C++'s: 7 an i32, 7u a u32. true, false. An operation of numbers written out only is refused:
///                its value is a number written out itself
///   operators    as C++ binds them: + - * / % (whole numbers), - ~ ! in front, << >> (the amount any whole
///                number), < <= > >= == != (give a bool), & | ^ (whole numbers), && || ! (bools), c ? a : b
///   functions    min max abs clamp(x, lo, hi); of floating numbers lerp(a, b, t) sqrt floor ceil trunc round
///                sin cos tan asin acos atan atan2(y, x) exp expm1 log log10 sinh cosh tanh asinh acosh atanh log2 log1p exp2 cbrt pow hypot copysign remainder fmin fmax fmod,
///                isnan isinf isfinite signbit (give a bool)
///   conversions  num_cast<To, From>(x), num_bit_cast<To, From>(x) - the nodes Cast and Bit Cast
/// What numbers.h fixes where C++ leaves the result open (a whole number / 0 ...) holds here as well.
class Formula {
 public:
  static constexpr std::size_t kMaxInputs = 16;
  /// The formula `text` over inputs of the types `types` (their names, "u32 f32": one for each input, in the order
  /// the inputs first appear in the text).
  Formula(std::string_view text, std::string_view types);
  bool ok() const { return error_.empty(); }
  /// Why it could not be read, or does not suit its types, with the place (empty when it could).
  const std::string& error() const { return error_; }
  /// The names the formula reads, in the order they first appear.
  const std::vector<std::string>& inputs() const { return inputs_; }
  /// The type of each input (as far as `types` names them).
  const std::vector<num::Kind>& types() const { return types_; }
  /// The type of what it gives (f64 when !ok()).
  num::Kind result() const { return result_; }
  /// Its value for these inputs (their bits, num::bits_of - in the order of inputs(); missing ones are 0), as bits of
  /// result(); 0 when !ok().
  u64 evaluate(const u64* bits, std::size_t count) const;
  /// The formula for a text and types (read once, kept).
  static const Formula& cached(const std::string& text, const std::string& types);
  /// The formula written the one canonical way (single spaces, brackets only where they change something - and
  /// around & | ^ << >> && of another operation and a comparison in a comparison, as compilers ask): what the
  /// node holds, and the body of its lambda in a Blueprint's C++. Empty when !ok().
  std::string text() const;
  /// The types written the one way ("u32 f32").
  std::string types_text() const;
  /// A formula without inputs, operations of numbers written out allowed: what the language computes for it (the
  /// converter asks it for a value it folds - tools/blueprint_cpp.sh --formula "tan(0.5)").
  static Formula constant(std::string_view text);

 private:
  friend struct FormulaParser;
  using Fn = u64 (*)(u64, u64, u64);
  struct Op { u8 code = 0; u8 args = 0; u16 index = 0; u64 bits = 0; Fn fn = nullptr; };
  struct Term {
    u8 code = 0;
    num::Kind kind = num::Kind::f64;  // (what it gives)
    num::Kind from = num::Kind::f64;  // (a conversion's From)
    u16 index = 0;
    int a = -1, b = -1, c = -1;
    u64 bits = 0;                     // (a number written out: its bits; a whole one before it has its type: its size)
    bool loose = false, minus = false, unsigned_ = false;  // (a whole number written out that takes its type from what it meets)
    u32 at = 0;                       // (where it is in the text)
  };
  std::string print(int term, int outer) const;
  Formula(std::string_view text, std::string_view types, bool constant);
  bool constant_ = false;
  std::vector<Term> tree_;
  int root_ = -1;
  std::vector<Op> code_;
  std::vector<std::string> inputs_;
  std::vector<num::Kind> types_;
  num::Kind result_ = num::Kind::f64;
  std::string error_;
};

// ---------------------------------------------------------------------------
// node library

struct PinDef {
  std::string id, label;
  PinType type = PinType::exec;
  json::Value def;       // default literal (data inputs)
  bool hidden = false;   // not drawn (advanced)
  std::string of = {};   // a value of an enum or a struct (or a list of them): its name
  u32 count = 0;         // a list of a fixed length: that many entries (a field's, a function's pin: TypeRef::count)
};
/// The `of` of an input that reads a list of whole numbers of any of their types (`List<u8>`, `List<i64>` ...: Text of
/// Bytes, Copy Bytes' Items) - in C++ a function over the list's items (logic::Items<T>). No place and no value is of it.
inline constexpr std::string_view kAnyWidth = "*";
/// The type a place takes from a pin it is made for (a variable, a function's input): a pin of kAnyWidth's is its own list type.
inline TypeRef place_type(const PinDef& p) { return {p.type, p.of == kAnyWidth ? std::string() : p.of}; }

struct ParamDef {
  std::string key, label;
  /// type: the setting names a type ("float", "text_list" ...) - the "Type" of a generic node
  /// (Select, Reroute, the list nodes). In a Blueprint's C++ it is that type: logic_select<Float>.
  /// field: the setting names a field of the struct variable the node's setting "variable" names
  /// (Set Field). In a Blueprint's C++ it is that member: Held.Damage = 2.0.
  /// scope: the function whose local variable the setting "variable" names; empty for a variable
  /// of the Blueprint. A Blueprint's C++ does not write it: the body the text stands in says it.
  /// path: from the variable the setting "variable" names to the place the node means - fields
  /// and list entries, ".Wheels[].Slip" (empty: the variable itself). Every "[]" has an index
  /// input of the node (path0, path1 ...). In a Blueprint's C++ it is that place:
  /// Cars[i].Wheels[j].Slip.
  enum class Kind : u8 { text, choice, variable, event, machine, state, key, sound, tag, integer, function, type, field, scope, path, actor_template } kind = Kind::text;   // (actor_template: a template of the level - kern/docs/runtime_actors.md)
  std::vector<std::string> choices;  // value, label pairs flattened for Kind::choice
  std::string def;
  bool with_lists = false;  // Kind::type: the list types are among them (not for the type of a list's items)
  bool enums_only = false;  // Kind::type: an enum of the Blueprint and nothing else (the enum nodes' "Enum")
  bool structs_only = false;  // Kind::type: a struct of the Blueprint and nothing else (the struct nodes' "Struct")
  bool optional = false;      // Kind::function: it may name none (Sort List without an Order: the items' own)
  bool keys_only = false;     // Kind::type: a type a map's or a set's keys can be (bool, a whole number, an enum, Text)
  /// Kind::choice: the setting names a class (an interface) of the engine by the rule of the engine's names
  /// ("App", "physics_World"). In a Blueprint's C++ it is that C++ type: func_engine_object<kern::App>(...).
  bool engine_class = false;
};
/// The types a Kind::type setting can name in the Blueprint `g` - its enums and structs among
/// them -, in the order they are offered.
std::vector<TypeRef> type_choices(const ParamDef& pd, const Graph& g);
/// The text that names a type in a setting: "float", "text_list"; an enum or a struct by its own
/// name ("Mode"), a list of its values as "Mode_list".
std::string type_text(const TypeRef& t);
/// The type a text names in the Blueprint `g` (false: none).
bool type_from_text(std::string_view text, const Graph& g, TypeRef& out);
/// A type as people read it: "Float", "Integer", "Text List", "Mode", "Mode List".
std::string type_label(const TypeRef& t);
inline std::string type_label(PinType t) { return type_label(TypeRef{t, {}}); }

class Context;

/// event: starts a chain. action: one step that always goes on (one exec output) or ends the
/// chain (none). pure: a value, no exec pins. flow: decides where the chain goes on - several exec
/// outputs, or one it may not take (Do Once, Gate). A Blueprint may hold it (one that describes nodes).
enum class KERN_BLUEPRINT_TYPE NodeKind : u8 { event, action, pure, flow };

struct NodeDef {
  std::string type, label, category, help;
  NodeKind kind = NodeKind::action;
  std::string event;     // events: the Event::type it handles (e.g. "logic.tick", "game.overlap")
  bool latent = false;
  bool loop = false;     // a loop: exec output 0 is its body (run again and again), output 1 follows it
  bool memory = false;   // keeps something between runs (a loop's index, Do Once, a Delay's wait, Random's
                         // sequence): in C++ the node has a member. A value with memory is new on every read.
  bool takes_first = false;  // a value whose first input it takes over where nothing reads that any more (Append: in a
                             // Blueprint's C++ Text&& - `O = text_append(std::move(O), x, "")` appends where O's characters are)
  bool first_entry_only = false;  // only its first exec input can lead on to an exec output; the others
                         // (Reset, Open, Close, Stop) change what the node keeps, and the path ends there
  int now_outputs = 0;   // latent: its first exec outputs that run with the call itself, not after a wait
                         // (Tween's Update runs with Play); the others always run later
  bool native = false;   // a Blueprint's C++ has it as a function (blueprint.h): a C++ compiler runs a
                         // Blueprint whose nodes all have one (native_ready)
  bool raises = false;   // a step that may run handlers of Blueprints before it goes on (Call Event, Call on
                         // Actor, a gameplay step that raises an event at once): whatever a Blueprint holds may
                         // have changed after it - no call holds a place inside a list across it
  bool world = false;    // reads or changes the world it runs in - the host's time, print, random numbers, other
                         // Blueprints, the engine: a Callback's function has no such node (latent, raising and
                         // remembering nodes, events and every node of the engine or the game are such nodes too)
  std::vector<PinDef> inputs, outputs;  // exec pins included, in drawing order
  std::vector<ParamDef> params;
  std::string keywords;
  u32 color = 0;         // header colour 0xRRGGBB (0 = by kind)
  /// Pins that depend on params / the graph (variables, Sequence outputs, Switch cases...).
  std::function<void(const NodeDef& def, const Node& node, const Graph& graph, std::vector<PinDef>& in, std::vector<PinDef>& out)> shape;
  /// Title that depends on params ("Set Score", "On Key F").
  std::function<std::string(const NodeDef& def, const Node& node)> title;
  /// What is wrong with this node's settings (a formula that does not parse...), or empty: check() reports it.
  std::function<std::string(const Node& node, const Graph& graph)> problem;
  /// Events: does this node handle `e`? (default: e.key is empty, or equals the node's first param / is "any").
  std::function<bool(const Node& node, const struct Event& e)> accepts;
  /// Runs the node. Returns the index of the exec output to continue with
  /// (among exec outputs), or kStop / kSuspend. Pure nodes write outputs and return kStop.
  std::function<int(Context& c)> run;
};

constexpr int kStop = -1;      // the chain ends here
constexpr int kSuspend = -2;   // latent: resumed later from the tick

class Library {
 public:
  void add(NodeDef def);
  const NodeDef* find(std::string_view type) const;
  /// A node of the library, to complete it: a module that knows what the node does binds that
  /// (NodeDef::run) to a node another one has described (the gameplay nodes). Null: no such node.
  NodeDef* edit(std::string_view type);
  const std::vector<std::unique_ptr<NodeDef>>& all() const { return defs_; }
  /// Resolved pins of a node (static or shaped).
  void pins(const Node& node, const Graph& graph, std::vector<PinDef>& in, std::vector<PinDef>& out) const;
  std::string title(const Node& node) const;
  /// Built-in nodes: events Begin Play / Tick / Custom Event / state machine
  /// events, flow, variables, math, logic, vectors, text, debugging.
  static Library& core();

 private:
  std::vector<std::unique_ptr<NodeDef>> defs_;
  std::unordered_map<std::string, std::size_t> index_;
};

/// The node library a graph uses: core + whatever the game registered.
Library& library();

struct Issue {
  u32 node = 0;          // 0 = the graph itself
  bool error = true;
  std::string text;
};
/// Unknown node types, links between missing pins or incompatible types,
/// unknown variables / events / states / functions, functions without exactly one entry,
/// unlinked required inputs, cycles of pure nodes.
std::vector<Issue> check(const Graph& g, const Library& lib = library());

// ---------------------------------------------------------------------------
// running graphs

/// What logic can do to the world. The game implements it (GameWorld), tests can fake it.
class Host {
 public:
  Host() = default;
  /// A host whose actors are of this world (where it has no objects of the engine): two sides a test compares, set
  /// up alike, are given the same one - as EngineObjects(world).
  explicit Host(WorldId world) : own_world_(world) {}
  virtual ~Host() = default;
  virtual f64 time() const = 0;                          // simulation seconds
  virtual void print(const std::string& text, bool screen) = 0;
  virtual void error(const std::string& text) = 0;
  /// Random numbers: deterministic per world (replays and the network agree).
  virtual u32 random() = 0;
  /// The game world behind this host (gameplay nodes), or null.
  virtual void* game() { return nullptr; }
  /// The actor of this name (Find Actor by Name - in the interpreter, with the JIT and in a Blueprint's
  /// class alike), or 0: none. A game's host: the actor of its world of that name (GameWorld::find_actor);
  /// a host without a world names none - unless it is one that names actors of its own (a test's: the
  /// instances of a runtime by name, for Call on Actor and Get Variable on Actor).
  virtual ActorRef find_actor(std::string_view name);
  /// The world of the actors this host's runtime names (an Actor's WorldId, kern/docs/project.md 7): the world of its
  /// objects of the engine (engine_objects) - a GameWorld's actors and its objects are one world -, and for a host
  /// without them one of its own (new_world, the same for the host's life).
  WorldId world();
  /// The logic runtime of another world whose actors' Blueprints this host reaches (kern/docs/project.md 7): a program's
  /// host reaches the worlds the program runs (a GameWorld it made that runs as `world`). Null - `why` says why - where
  /// it reaches none: a world's host, and every host but a program's, reaches the actors of its own world alone (from a
  /// world to the program or to another world there is no way through an Actor).
  virtual class Runtime* world_runtime(WorldId world, std::string& why);
  /// A function of the engine, by the name of its node - what the engine's nodes do in the
  /// interpreter, with the JIT, and in a Blueprint's class that has no objects of the engine
  /// (kern/logic/engine_api.h; see engine_objects below). `in`: the node's inputs in their order; `out`: its outputs, given as
  /// their zeros. False: this host has no such function (the outputs stay as they are).
  virtual bool engine(std::string_view function, const std::vector<Value>& in, std::vector<Value>& out);
  /// The objects of the engine behind that door (kern/logic/engine_host.h), where the host lets a
  /// Blueprint's class call the engine's functions on them itself: typed, without the door
  /// (kern/logic/engine_direct.h - what it does then is what `engine` does with the same call). Null:
  /// this host has none, or wants every call at its door (a test that writes the calls down) - the
  /// class calls `engine`.
  virtual class EngineObjects* engine_objects();
  /// A call a Blueprint's class made on those objects itself failed (EngineObjects::error says why):
  /// what `engine` does with a call that fails.
  virtual void engine_failed(std::string_view function);
  /// Native code: the host compiles the WebAssembly module of an instance (asynchronously)
  /// and calls jit_ready(id, function) when it is linked. False: no compiler here (interpreter).
  virtual bool jit_compile(const std::vector<u8>& module, i32 id);
  virtual void jit_release(i32 function);

 private:
  WorldId own_world_ = 0;
};

/// The platform's compiler for generated WebAssembly (the browser's, through kern.mjs).
/// False where there is none (native builds): graphs then run in the interpreter or as
/// C++ compiled into the binary.
bool platform_jit_compile(const std::vector<u8>& module, i32 id);
void platform_jit_release(i32 function);

// ---------------------------------------------------------------------------
// The C++ notation (docs/blueprint_cpp.md)
//
// A Blueprint and its C++ text are one thing in two notations. The text is a fixed subset of
// C++: one struct, the variables as members, the functions and events as methods, every node one
// statement or one expression. to_cpp writes it the one canonical way; from_cpp reads it back as
// the same Blueprint and refuses, with the place and the reason, whatever is not in the subset.

/// The Blueprints of a project by name - a level's: by the name of the actor that has it. Null:
/// none of that name.
using Blueprints = std::function<const Graph*(std::string_view)>;
/// "Random::range": the name a function of a library has where it is used.
std::string library_function(std::string_view library, std::string_view function);
/// The libraries a Blueprint uses, with those they use, each once and after the ones it uses
/// itself (what is declared first comes first). False: one is not there, is no library, or
/// uses itself through others - `error` says which.
bool libraries_of(const Graph& g, const Blueprints& all, std::vector<std::string>& out, std::string* error = nullptr);
/// Brings what a Blueprint holds of its libraries up to date - what it uses of them: how the
/// functions look that its nodes call, and the types it names (in its variables, in what its
/// functions take, give and keep, in the settings of its nodes - and those the fields of these
/// are of), in front of its own. What it does not use it does not hold: a library that changes
/// elsewhere leaves it as it is. `whole`: everything it could use - every type of its libraries
/// and every function of those it names in `uses` (what a text may name while it is read, what
/// an edit may pick). False: a library is not there, or a type or function the Blueprint needs
/// of it - or a type it holds would be declared twice.
bool take_libraries(Graph& g, const Blueprints& all, std::string* error = nullptr, bool whole = false, const class Library* lib = nullptr);
/// The Blueprint with its libraries as one graph, as the interpreter and the JIT run it and as
/// the rules that follow calls judge it: the functions it calls of its libraries - and those
/// they call - with their bodies, under their names "Library::function". The Blueprint's own
/// nodes keep their ids; a library's nodes have ids above them. A Blueprint that uses no library
/// is the graph it is. False: a library is not there, or the Blueprint holds something of one
/// that the library has otherwise (take_libraries brings that up to date).
bool link(const Graph& g, const Blueprints& all, Graph& out, std::string* error = nullptr, const class Library* lib = nullptr);

/// The Blueprint as C++. False: the graph cannot be written (unknown node types, names that are
/// no C++ names - check() reports the same) and `error` says why.
/// `layout` false: the code alone, without the KERN_LAYOUT block that says where the nodes are in
/// the graph view (what Studio shows; apply_cpp reads it back).
bool to_cpp(const Graph& g, const std::string& name, std::string& out, std::string* error = nullptr, const Library& lib = library(), bool layout = true);
/// The class to_cpp writes with each of its member functions declared, not defined, and no layout: the same class - its
/// members, its types, the same layout of an object of it - for a module of classes compiled after one that has it, which
/// calls it there (game::blueprint_classes, BlueprintClassesOf::declared). `defined`: the member functions to_cpp defines
/// in the class, by name - a module that has the class keeps each of them, out of line and visible (its glue).
bool to_cpp_declared(const Graph& g, const std::string& name, std::string& out, std::vector<std::string>* defined = nullptr,
                     std::string* error = nullptr, const Library& lib = library());
/// The Blueprint a C++ text is. False: `error` says what is not a Blueprint, with line and column.
bool from_cpp(std::string_view text, Graph& out, std::string* name = nullptr, std::string* error = nullptr, const Library& lib = library(), const Blueprints& all = {});
/// The Blueprint a C++ text is, as a change to `before`. A text without its KERN_LAYOUT block
/// keeps, for every node it still has, the id, the place and the comment the node has in
/// `before`; a new node gets a new id and a place next to the node before it; the comment boxes
/// stay. (With a KERN_LAYOUT block the text says all of that itself, as for from_cpp.)
bool apply_cpp(std::string_view text, const Graph& before, Graph& out, std::string* error = nullptr, const Library& lib = library(), const Blueprints& all = {});
/// The one canonical form of a graph - what reading its own C++ gives: the nodes in the order
/// the text names them, only the values and settings that differ from their defaults, formulas
/// in their one spelling. It is the same Blueprint (same_blueprint) and runs exactly as `g`.
bool canonical(const Graph& g, Graph& out, std::string* error = nullptr, const Library& lib = library());
/// The same Blueprint whatever the order its nodes and wires are stored in: variables,
/// functions, state machines, comment boxes, and node by node (by id) type, place, comment,
/// settings and typed-in values as they take effect, and the same wires.
bool same_blueprint(const Graph& a, const Graph& b, std::string* difference = nullptr, const Library& lib = library());
/// A name the notation can write as a C++ name: letters, digits and _, not starting with a
/// digit, no C++ keyword and none of the notation's own names (Float, loop, n12, go12, on12 ...).
bool cpp_name_ok(std::string_view name);
/// The class name for the Blueprint of `owner` (an actor's name, "Level"): the name as a C++
/// name ("Door 1" is Door1) that nothing in the class has - a function called like its class
/// would be its constructor.
std::string cpp_class_name(std::string_view owner, const Graph& g);
/// Why a graph cannot be written as C++ (empty: it can), and the node that is about (0: the
/// graph itself). check() reports the same as an error.
std::string cpp_problem(const Graph& g, u32* node = nullptr, const Library& lib = library());
/// Can a C++ compiler run this Blueprint's text as it stands (kern/logic/blueprint.h has a typed
/// function for each of its nodes, nothing is looked up at run time)? `why`: what is missing.
bool native_ready(const Graph& g, std::string* why = nullptr, const Library& lib = library());
/// Documents from before names had to be C++ names: renames the variables, functions and function
/// pins C++ cannot write ("Ball Seen" becomes BallSeen, "Text" TextValue), and every use with
/// them. Returns what was renamed (old, new); nothing for a graph whose names are fine.
std::vector<std::pair<std::string, std::string>> cpp_names(Graph& g, const Library& lib = library());

/// Generated code (WebAssembly from the JIT) works on this
/// layout: f64 slots for numeric variables and node state, an i32 continuation stack,
/// and per node a table of exec targets. Everything else calls back into the C++ nodes.
struct CodeLayout {
  static constexpr int kNodeSlots = 8;   // per node: 4 state + 4 data outputs
  static constexpr int kStack = 512;     // continuation entries (pc, entry): at least; an instance has as
                                         // many as its graph can ever need (Instance::stack_capacity)
  static constexpr int kStackMost = 1 << 17;  // a graph that could need more is not compiled by the JIT (the bound is what it can
                                              // ever need: every node that leaves something to go on with open in each of 66 nested chains)
};

/// Compiles an instance's graph to a WebAssembly module (the JIT's input).
std::vector<u8> compile_wasm(const class Instance& inst);
/// Content hash of a graph (places and comments are left out, everything else changes it).
u64 graph_hash(const Graph& g);
/// The keys of Blueprints worked out so far (blueprint_key), by name: given along while a program or a world adds its
/// Blueprints, each library's key is worked out once there.
using BlueprintKeys = std::unordered_map<std::string, u64>;
/// What a Blueprint's C++ class is registered under (register_native_blueprint): its own content (graph_hash) and the key
/// of each library it uses (Graph::uses, the engine's libraries among them) - what the one graph it runs as with them
/// (logic::link) is made of; the same inputs, the same graph. A Blueprint that uses none: its graph_hash. 0: a library it
/// uses is not there (nothing is registered under 0). `known`: the keys worked out before, and where this one is put.
u64 blueprint_key(const Graph& own, const Blueprints& all, BlueprintKeys* known = nullptr);
/// What a program needs of a Blueprint that runs as its class (Runtime::add with its key): the graph without the bodies the
/// class runs - its variables, types, functions (what they take and give: the names and types of their pins - not their
/// local variables, not what a pin is when nothing is given), machines and what it uses and implements stay - no help texts;
/// of its nodes only its events and what feeds their inputs (the engine runs an event's own side: Instance, as_class), the
/// nodes that wait (the engine holds their waits: Runtime::wait) and the wires between those - each with its id, by which
/// the class and the engine name it (NativeBlueprint::run). A program built with its classes carries its Blueprints so (tools/blueprint_cpp --shell): it
/// does not read, hash or hold what it never runs.
Graph class_shell(const Graph& g, const Library& lib = library());

/// A Blueprint compiled from its C++ text (kern/logic/blueprint.h, docs/blueprint_cpp.md), as the
/// engine reaches it: by name, at the boundary. Inside, the class calls its own functions and
/// reads its own members directly. logic::native_glue writes the class that implements this.
/// What a Blueprint's class has of the world it runs in. The engine sets it (NativeBlueprint::
/// attach); a class somebody just makes has none - nothing is printed, time stands still.
struct BlueprintWorld {
  class Host* host = nullptr;
  class Runtime* runtime = nullptr;
  class Instance* instance = nullptr;
  ActorRef self = 0;
  i32* counters = nullptr;  // the runtime's shared counters ([3] loop passes this step, [1] their limit)
  /// The host's objects of the engine (Host::engine_objects): the class calls the engine's functions
  /// on them itself. Null: through the host's door (Host::engine).
  class EngineObjects* engine = nullptr;
};
/// Where a call by name puts what the function gave (Instance::call, NativeBlueprint::call): a vector,
/// or places the caller holds - as many as it has; what does not fit is left out. A call from a
/// Blueprint's class on another one (BlueprintCore::func_call_on) gives its places: no memory asked for.
class Results {
 public:
  Results(std::vector<Value>& grow) : grow_(&grow) {}  // NOLINT (implicit: a vector is one)
  explicit Results(std::span<Value> places) : places_(places) {}
  void clear() {
    if (grow_) grow_->clear();
    given_ = 0;
  }
  void push_back(Value v) {
    if (grow_) grow_->push_back(std::move(v));
    else if (given_ < places_.size()) places_[given_++] = std::move(v);
  }
  Results& operator=(std::initializer_list<Value> values) {
    if (grow_) { grow_->assign(values); return *this; }
    given_ = 0;
    for (const Value& v : values) push_back(v);
    return *this;
  }
  /// How many it holds.
  std::size_t size() const { return grow_ ? grow_->size() : given_; }

 private:
  std::vector<Value>* grow_ = nullptr;
  std::span<Value> places_;
  std::size_t given_ = 0;
};
class NativeBlueprint {
 public:
  virtual ~NativeBlueprint() = default;
  /// The world the class runs in: set once, before anything runs.
  virtual void attach(const BlueprintWorld& world) = 0;
  /// A chain starts at the node with the id `node`: the handler of an event, or a node that waited (Delay ...) and goes on
  /// (entry Context::kResume). The runtime has decided that it runs (Runtime::fire, the same for every tier) and has put
  /// the event's values on the node's outputs (Instance::output). (By the node's id, not its place in the graph's list: a
  /// program carries a Blueprint that runs as its class as its class_shell - the same ids, fewer nodes.)
  virtual void run(u32 node, int entry) = 0;
  /// As Instance::call (false: no such function, `results` empty).
  virtual bool call(std::string_view function, std::span<const Value> args, Results& results) = 0;
  virtual bool get(std::string_view variable, Value& out) const = 0;
  virtual bool set(std::string_view variable, const Value& value) = 0;
  /// The class's object, where `type` is the key of its class (class_key): what the program's own C++
  /// calls directly (kern/logic/blueprint_class.h). Null for the key of any other class - and from a
  /// NativeBlueprint that is no Blueprint's class.
  virtual void* object(const void* type) {
    (void)type;
    return nullptr;
  }
  /// This object becomes the one of its class that the program's C++ (blueprint<T>()) and its exports call
  /// (kern/logic/blueprint_class.h, bind_blueprint_object) - false, with an error (kern::fail), while another object
  /// of the class is bound. (The program's runtime binds each of its Blueprints when it starts - kern/game/program.h;
  /// a world's are bound by the program that calls them, bind_blueprint.)
  virtual bool bind_class() { return true; }
  /// ... and it is called so no more (when it is the one bound).
  virtual void unbind_class() {}
};
/// The key of the class T, one in the whole program (an inline variable has one address): what
/// NativeBlueprint::object is asked by.
template <class T> inline constexpr char class_key = 0;
using NativeBlueprintFactory = std::unique_ptr<NativeBlueprint> (*)();
/// The order of a function's inputs: those by reference come first. An input by value has a
/// default (`Float by = 0.5`), a reference has none (the call names its place) - and in C++ every
/// input after one with a default has one. The first input by value that stands before a
/// reference, or null: the order is right.
const FunctionPin* input_before_reference(const Function& f);
/// What is wrong then, as check() and the notation say it.
std::string input_order_problem(const Function& f, const FunctionPin& early);
/// Puts a function's inputs in that order, keeping the order among the references and among
/// the values.
void order_inputs(Function& f);
/// The engine goes into a Blueprint's class (Instance::call, a handler). What a class holds only
/// while it runs - the entries beside its lists (kern::List, nodes.h) - is that visit's: it stays
/// until the engine is out again, and is gone the next time it goes in. The engine may be in a
/// class already - a step of the class that makes the engine run a handler -: that is the same
/// visit.
namespace beside {
struct State {   // (one for the program, defined by the engine - logic.cpp -, never by a module of classes: KERN_SHARED)
  KERN_SHARED static u64 visit;
  KERN_SHARED static int depth;
};
inline u64& visit() { return State::visit; }
inline int& depth() { return State::depth; }
struct Visit {
  Visit() {
    if (depth()++ == 0) ++visit();
  }
  ~Visit() { --depth(); }
  Visit(const Visit&) = delete;
  Visit& operator=(const Visit&) = delete;
};
}  // namespace beside
/// Code compiled into the binary: the class of the Blueprint with this content hash. A graph with
/// that hash then runs as this class (Runtime::native), not in the interpreter or the JIT.
void register_native_blueprint(u64 hash, NativeBlueprintFactory make);
/// Is a class registered under this key (register_native_blueprint): a Blueprint with that key runs as it.
bool native_blueprint_registered(u64 key);
/// How many keys have a class: more once a module of classes is loaded (KernModule.loadClasses) - what was worked out
/// from which Blueprints have a class is worked out again then.
std::size_t native_blueprint_count();
/// The keys that have a class (register_native_blueprint), in no order.
std::vector<u64> native_blueprint_keys();
/// Where the engine calls a function of a compiled Blueprint class by name, the class's glue says
/// when the function itself begins (true) and when it has returned (false): what converts the
/// arguments and the results is outside. For a host that measures the class's own work - a test
/// counts how often it asks for memory. Null: nobody asks.
inline void (*native_probe)(bool begins) = nullptr;
inline void native_call(bool begins) {
  if (native_probe) native_probe(begins);
}
/// The C++ that makes a Blueprint's class reachable by name and registers it under the graph's
/// hash: compiled after the Blueprint's text (to_cpp(g, name)) in the same source. For graphs that
/// are native_ready. It is glue for the engine, not part of the notation: nothing to edit there.
/// `space`: the namespace the class stands in (the glue is written into it too), empty: none.
/// `all`: the Blueprints of the project, for a Blueprint that uses libraries - it is registered
/// under the hash of the one graph it is with them (logic::link), as Runtime::add looks it up.
/// `held_only`: only how the class's structs are held as values (detail::Held) - what its text
/// needs to compile in a program that calls the class directly, without registering it
/// (tools/blueprint_cpp --classes).
/// `jobs`: the class's jobs (Function::job) are registered with the engine (kern::jobs::define) - where the project is
/// the program (tools/blueprint_cpp --jobs, kern/tools/project_sources.sh); where a C++ program is, its KERN_JOB are.
bool native_glue(const Graph& g, const std::string& name, std::string& out, std::string* error = nullptr, const Library& lib = library(), std::string_view space = {},
                 const Blueprints& all = {}, bool held_only = false, bool jobs = false);

struct NodeState {           // per node instance: Do Once, Gate, Flip Flop, loops, latent waits
  f64 time = 0, a = 0, b = 0;
  i64 counter = 0, index = 0, last = 0;
  bool flag = false, flag2 = false;
  Value value;
  std::vector<ActorRef> list;  // a loop over things: what it goes through (For Each Actor with Tag)
};

class Runtime;

/// One graph running for one owner (an actor, or the level).
class Instance {
 public:
  /// A place as the interpreter finds it: the variable that holds it and the steps from there -
  /// the indices as they were when the place was named. A reference input of a function is such
  /// a place for as long as its call runs (the place the caller named).
  struct Spot {
    std::string key;              // the variable's key (a local variable's: "<function>.<name>")
    int entry = -1, output = -1;  // or - an input by value, read only - that output of the function's entry node
    /// Or - the path led beside a list - the entry of its own that stands there, with the zero of
    /// the items' type. Whoever has the place has that entry: a function that was given it as a
    /// reference, and whatever that function gives it to.
    struct Beside {
      TypeRef type;
      Value value;
    };
    std::shared_ptr<Beside> beside;
    /// Or - a place of the engine - the node of the engine that bound it (its compiled index): what is
    /// there is what the engine holds now, read through the door ("<function>@get") and set back
    /// ("<function>@set") with the inputs the node was given when it ran.
    int bound = -1;
    struct Step {
      std::string field;          // a field by its name; empty: a list entry
      i64 index = 0;
    };
    std::vector<Step> steps;
  };
  /// `as_class`: it runs as its class (Runtime::add found it compiled into the program) - the interpreter's tables of its
  /// nodes (their pins, values, wires) are made only for its events and what feeds them, which the engine still runs
  /// here (an event's own side: Every N Seconds counts its time; what it hands the handler); the rest the class runs.
  Instance(Runtime& rt, Graph graph, ActorRef self, std::string name, bool as_class = false);
  ~Instance();
  Instance(const Instance&) = delete;
  Instance& operator=(const Instance&) = delete;
  ActorRef self() const { return self_; }
  const std::string& name() const { return name_; }
  const Graph& graph() const { return graph_; }
  Value get(std::string_view variable) const;
  bool set(std::string_view variable, const Value& v);
  /// Current state of a machine ("" = none).
  std::string state(std::string_view machine) const;
  bool set_state(std::string_view machine, std::string_view state);
  bool disabled() const { return disabled_; }
  /// Calls a function of this graph and runs it to its end: `results` gets its outputs in the
  /// function's order (the defaults where no Return node set them). Missing arguments take the
  /// inputs' defaults. False: no such function or no entry node - `results` then holds the
  /// defaults. (A function cannot call itself - a rule, check() - but an event it raises may
  /// call it again while it runs: that is a call like any other, as in the Blueprint's C++.)
  /// A reference input (FunctionPin::ref) takes its argument as the value the function starts
  /// from; what the function made of it stands behind the outputs in `results`, for every
  /// reference input that is not const, in the inputs' order.
  bool call(std::string_view function, const std::vector<Value>& args, std::vector<Value>& results);
  /// The same into places the caller holds (`given`: how many the function filled; the rest are
  /// left as they are) - a Blueprint's class answers without asking for memory (Runtime::call_on
  /// from a class).
  bool call_into(std::string_view function, std::span<const Value> args, std::span<Value> results, std::size_t& given);
  /// The same from a call node of this graph (Call Function, Function Value). The call belongs to
  /// the chain it is made in: it is no chain of its own for how deep events may nest - in the
  /// Blueprint's C++ it is a call like any other.
  bool call_inside(std::string_view function, const std::vector<Value>& args, std::vector<Value>& results);
  /// The same for a function with reference inputs: `places[k]` is the place the call gives the
  /// function's k-th input, if that one is a reference (its entry in `args` is not read).
  bool call_inside(std::string_view function, const std::vector<Value>& args, std::vector<Value>& results, const std::vector<Spot>& places);
  /// A Callback of this Blueprint's function (Make Callback): the engine calls it with the inputs after
  /// `place` (where `bound`: the place its first input, a const reference, is - read when it is called).
  /// It is unbound once this Blueprint has ended.
  std::shared_ptr<const Callable> callable(const std::string& function, bool bound, Spot place);
  /// A variable's value, to change it in place (a list: Value::edit). Null for a number - those
  /// live in the slots, use set -, for a name that is none, and for a Blueprint that runs as its
  /// class (its variables are that class's members).
  Value* variable(std::string_view name);
  /// The same for the variable a node's settings name ("variable", and "scope" for a local
  /// variable of a function) - what the variable nodes read and change. A local variable is held
  /// here like any other; every call of its function starts it with its default.
  Value get(const Node& n) const;
  bool set(const Node& n, const Value& v);
  Value* variable(const Node& n);
  /// The place a node names under `prefix` ("": its own; "<input>.": what a call gives that
  /// reference input), with the path's list entries at `indices`. Naming it finds it: where the
  /// path leads beside a list, the place goes on in an entry of its own (Spot::beside) - what
  /// kern::List gives there in a Blueprint's class. Naming a place changes nothing. False: it
  /// names none.
  bool spot(const Node& n, std::string_view prefix, const std::vector<i64>& indices, Spot& out) const;
  /// What is at the place a node names (Graph::place_of) - its variable, or what the node's path
  /// leads to in it. `indices`: the path's list entries, in its order. Beside a list there is an
  /// entry with the defaults.
  Value place(const Node& n, const std::vector<i64>& indices) const;
  /// Changes what is at that place: `change` gets the value there and leaves what it is to be.
  /// Beside a list `change` gets an entry with the defaults, and nothing of it is kept - the same
  /// a Blueprint's class does there (kern::List). False: no such place.
  bool change(const Node& n, const std::vector<i64>& indices, const std::function<void(Value&)>& change);
  /// How many chains of this Blueprint are running, one inside the other (more than one: an event
  /// a running chain raised has reached a handler of the same Blueprint).
  int chains() const { return active_; }
  /// The same for functions of numbers: the first output (`fallback` when the call fails).
  f64 call_number(std::string_view function, std::initializer_list<f64> args, f64 fallback = 0);
  bool has_function(std::string_view function) const { return fn_index_.count(std::string(function)) != 0; }
  /// Where this Blueprint's Random nodes start from: drawn from the host's random numbers once,
  /// when a Random node first asks (deterministic per world; a Blueprint without Random draws
  /// nothing). Each node has a sequence of its own from it (logic::random).
  u32 seed();
  /// What output `out` of node `node` holds (both by their place: in the graph's list, among the
  /// node's outputs) - an event's values when its handler starts.
  const Value& output(int node, int out) const { return nodes_[static_cast<std::size_t>(node)].outputs[static_cast<std::size_t>(out)]; }
  /// The same of the node with the id `node` (a Blueprint's class names its events by their ids: NativeBlueprint::run).
  const Value& output_of(u32 node, int out) const { return output(index_.at(node), out); }
  /// A Return node: the running call of `function` ends with these outputs (by output name).
  /// False outside that function's own chain (the chain then just ends).
  bool return_values(std::string_view function, const std::vector<std::pair<std::string, Value>>& values);
  /// Runs as machine code (its own C++ class, or JIT-compiled WebAssembly) instead of the
  /// interpreter.
  bool compiled() const { return blueprint_ || jit_fn_ >= 0; }
  /// It runs as its class, compiled into the program (kern/logic/blueprint_class.h) - not in the interpreter.
  bool native() const { return blueprint_ != nullptr; }
  const char* tier() const { return blueprint_ ? "native C++" : jit_fn_ >= 0 ? "compiled (WebAssembly)" : jit_pending_ ? "compiling" : "interpreter"; }
  /// Where it runs as its compiled class T, the object of that class (null: it runs otherwise, or as
  /// another class) - what the program's own C++ calls directly (kern/logic/blueprint_class.h).
  template <class T> T* native_object() const { return blueprint_ ? static_cast<T*>(blueprint_->object(&class_key<T>)) : nullptr; }
  /// It is the object of its class the program calls from now on (NativeBlueprint::bind_class) - false, with an
  /// error, while another object of the class is bound; one that runs otherwise has no class: true.
  bool bind_class() { return !blueprint_ || blueprint_->bind_class(); }
  void unbind_class() {
    if (blueprint_) blueprint_->unbind_class();
  }
  i32 id() const { return id_; }

  // ---- generated code support (the JIT's modules call these) ----
  /// Runs the C++ function of node `node` (returns the exec output ordinal, kStop or kSuspend).
  int call_node(int node, int entry);
  /// Input `pin` (index) of node `node`, as a number.
  f64 read_pin(int node, int pin);
  /// Whether node `node` is generated inline (else generated code calls call_node).
  bool inline_node(int node) const;
  bool inline_pure(int node) const;
  f64* slots() { return slots_.data(); }
  i32* stack() { return stack_.data(); }
  /// Where generated code finds the stack: {its address, its capacity} - the stack grows (a
  /// function that calls itself leaves something open in every call), so the code reads them here.
  i32* stack_cell() { return stack_cell_; }
  /// A Call Function node: the function's index (-1: another node), and the node its body begins at.
  int calls_fn(int node) const { return calls_fn_[static_cast<std::size_t>(node)]; }
  int fn_entry(int f) const { return fn_entry_[static_cast<std::size_t>(f)]; }
  /// call_node's answer for a Call Function node whose call began: go on at the function's entry.
  static constexpr int kEnterCall = 1000;
  /// call_node(-2): generated code found its stack full - make it larger.
  static constexpr int kGrowStack = -2;
  /// How many continuations the stack holds: as many as this graph can ever leave open (a node
  /// leaves some at most once in each running chain, and chains nest 64 events deep at most) -
  /// generated code never runs out of it where the interpreter and the Blueprint's class go on.
  int stack_capacity() const { return stack_capacity_; }
  i32* exec_table() { return exec_table_.data(); }
  int var_slot(std::string_view name) const;
  int var_slot(const Node& n) const;
  int node_slot(int node) const { return node_slot_base_ + node * CodeLayout::kNodeSlots; }
  /// Data output index -> slot (inline nodes with outputs other generated code / C++ read), -1 none.
  int out_slot(int node, int out) const;
  std::size_t node_count() const { return nodes_.size(); }
  const Node& node_at(int i) const { return *nodes_[static_cast<std::size_t>(i)].node; }
  const NodeDef* def_at(int i) const { return nodes_[static_cast<std::size_t>(i)].def; }
  const std::vector<PinDef>& inputs_at(int i) const { return nodes_[static_cast<std::size_t>(i)].in; }
  const std::vector<PinDef>& outputs_at(int i) const { return nodes_[static_cast<std::size_t>(i)].out; }
  struct SourceRef { int node = -1, pin = -1; };
  SourceRef source_of(int node, int input) const {
    const auto& s = nodes_[static_cast<std::size_t>(node)].data_in[static_cast<std::size_t>(input)];
    return {s.node, s.pin};
  }
  const Value& literal_of(int node, int input) const { return nodes_[static_cast<std::size_t>(node)].literal[static_cast<std::size_t>(input)]; }
  std::pair<int, int> exec_target(int node, int ordinal) const;
  int exec_outputs(int node) const { return static_cast<int>(nodes_[static_cast<std::size_t>(node)].exec_out.size()); }
  int exec_table_offset(int node) const { return exec_table_offset_[static_cast<std::size_t>(node)]; }
  /// Generated code ran node `node` (the editor's live view).
  void trace_node(int node);
  /// Shared counters the generated code checks: [0] nodes run this step, [1] limit, [2] tracing.
  i32* counters();

 private:
  friend class Runtime;
  friend class Context;
  void enter_compiled();              // copies interpreter state into the slots (tier switch)
  struct CNode {                     // compiled node
    const NodeDef* def = nullptr;
    const Node* node = nullptr;
    std::vector<PinDef> in, out;
    std::vector<int> exec_out;       // output index -> compiled index of the exec target (-1 none), by exec output order
    std::vector<int> exec_out_entry; // entry (exec input index) at the target
    struct Source { int node = -1, pin = -1; };
    std::vector<Source> data_in;     // per input: linked output (node, out index)
    std::vector<Value> literal;      // per input: literal / default
    std::vector<int> exec_in_index;  // input index -> exec input ordinal (-1 data)
    std::vector<Value> outputs;      // last output values
    NodeState state;
    int running = 0;                 // events: handlers of this node that are running (a handler that raises its own event)
    bool fresh = false;              // a value that is new on every read (Random), or one that passes such a value on
    bool fed_fresh = false;          // one of its inputs reads such a value
  };
  struct Machine {
    const StateMachine* def = nullptr;
    u32 state = 0;
    f64 entered = 0;
  };
  bool call_function(std::string_view function, const std::vector<Value>& args, std::vector<Value>& results, bool inside, const std::vector<Spot>* places = nullptr);
  bool call_class(std::string_view function, std::span<const Value> args, Results& results);  // (the class's: NativeBlueprint::call)
  Value read(const Spot& s) const;
  /// A place of the engine (Spot::bound): its function, the inputs its node was given, its type and
  /// what the engine holds there now (the zero of the type where it holds nothing - false: the host
  /// has been told why).
  bool bound_now(const Spot& s, std::string& function, std::vector<Value>& in, TypeRef& t, Value& now) const;
  /// How long each list of any length (each map) is that the place goes through, outermost first - up to the first
  /// the place lies beside (Runtime::held_lost: a call that holds the place checks them after it).
  std::vector<std::size_t> lengths_on(const Spot& s) const;
  bool write(const Spot& s, const std::function<void(Value&)>& change);
  std::vector<std::vector<Spot>> refs_;                   // per function: where its reference inputs are, for the call that runs
  Value held(const std::string& key) const;
  bool hold(const std::string& key, const Value& v);
  /// The local variables of every function, as they are now - and back (Runtime::fire: a handler
  /// that starts in a running Blueprint may call a function that is in the middle of a call).
  std::vector<Value> locals() const;
  void set_locals(const std::vector<Value>& values);
  /// What its functions hold of their calls - parameters and local variables - as it is now,
  /// and back: for a call that starts while the Blueprint is in the middle of one.
  struct Held { std::vector<std::vector<Value>> parameters; std::vector<Value> locals; std::vector<std::vector<Spot>> refs; };
  Held held_calls() const;
  void set_held_calls(Held held);
  struct Local { std::string key; Value init; };
  std::vector<std::vector<Local>> locals_;                // per function: its local variables
  std::unordered_map<std::string, TypeRef> var_types_;    // what is held under a key
  /// What a call of a function that is already running (it calls itself, directly or through
  /// others, or an event it raised reaches it again) keeps of the call it interrupts: that call's
  /// parameters, local variables, and what its steps gave and its loops keep. The interrupted
  /// call has them back when the inner one is over - as the Blueprint's class has them in its
  /// method's own parameters and locals.
  struct Kept {
    std::vector<Value> parameters, locals;
    std::vector<std::pair<std::vector<Value>, NodeState>> nodes;  // (by fn_nodes_)
    std::vector<f64> slots;  // their slots (a loop's index, what generated code reads), the entry's first
  };
  struct Frame {                     // a function call that is running
    int function = -1;               // index in graph_.functions
    int depth = 0;                   // Runtime::depth_ of the call's own chain
    i32 stack_base = 0;              // generated code: continuation depth when the call began
    bool returned = false;
    std::vector<Value> results;
    // A call a node of the graph makes (Call Function) runs in the chain of the caller: no call of
    // C++, a frame - the chain goes on at the function's entry, and where the call's continuations
    // begin (`base`) a mark stands that ends the call (kAfterCall). So how deep functions call each
    // other does not depend on the machine's stack.
    bool trampoline = false;
    int call_node = -1;
    std::size_t base = 0;
    std::vector<Spot> outer_refs;
    std::vector<Spot> held;                         // the places in lists the call holds (by reference)
    std::vector<std::vector<std::size_t>> lengths;  // and how long those lists were when it began
    std::unique_ptr<Kept> kept;
  };
  static constexpr int kAfterCall = -1000;  // the entry of the mark that ends a call (Frame::trampoline)
  /// The call's beginning and end (call_function, and the chain's own frames): the inputs bound,
  /// what an interrupted call of the same function has kept, its locals at their defaults.
  bool enter_call(int f, const std::vector<Value>& args, const std::vector<Spot>* places, bool inside, Frame& frame);
  void leave_call(Frame& frame);
  /// Call Function at node `n` in a chain of the interpreter: 1 the call began (the chain goes on
  /// at the entry, `n` is that), 0 no call (the function has no body: on after the node), -1 the
  /// chain is stopped (calls nest too deep).
  int begin_call(int& n, std::vector<std::pair<int, int>>& stack);
  /// The mark of a call is reached: its results on the node's outputs; the node to go on at.
  int end_call(int n, int& entry);
  Runtime& rt_;
  Graph graph_;
  ActorRef self_ = 0;
  std::string name_;
  std::vector<CNode> nodes_;
  std::unordered_map<u32, int> index_;  // node id -> compiled index
  std::unordered_map<std::string, Value> vars_;   // non-numeric variables
  std::unordered_map<std::string, int> var_slots_; // numeric variables live in slots
  std::vector<Machine> machines_;
  std::unordered_map<std::string, int> fn_index_;  // function name -> index in graph_.functions
  std::vector<int> fn_entry_;         // per function: compiled index of its entry node (-1 none)
  std::vector<int> fn_running_;       // per function: its calls that are running now
  std::vector<std::vector<int>> fn_nodes_;  // per function: the steps of its body (what a call that interrupts another keeps of it)
  std::vector<int> calls_fn_;         // per node: the function a Call Function node calls (-1: none, or another node)
  std::vector<int> events_;           // the event nodes, by node id: the order handlers of one event run in
  std::vector<Frame> frames_;
  std::vector<f64> slots_;            // fixed size: generated code holds absolute addresses
  std::vector<i32> stack_;            // [0] = depth, then (pc, entry) pairs
  int stack_capacity_ = CodeLayout::kStack;
  i32 stack_cell_[2] = {0, 0};          // {address of stack_, stack_capacity_}: what generated code reads
  void stack_moved();                  // (stack_ was assigned: the cell again)
  void grow_stack();                   // twice the capacity, what it holds kept
  void push_cont(int node, int entry); // a continuation onto stack_ (it grows)
  bool jit_fits_ = true;              // (false: the graph could need more than kStackMost - it stays in the interpreter)
  std::vector<i32> exec_table_;       // per node: (target, entry) per exec output
  std::vector<int> exec_table_offset_;
  int node_slot_base_ = 0;
  i32 id_ = 0;
  i32 jit_fn_ = -1;                   // table index of the compiled run function
  bool jit_pending_ = false;
  std::unique_ptr<NativeBlueprint> blueprint_;  // the Blueprint as its compiled C++ class (register_native_blueprint)
  u32 seed_ = 0;                      // seed()
  bool seeded_ = false;
  int active_ = 0;                    // chains of this instance that are running (nested: events, calls)
  bool stopping_ = false;             // the loop guard: disabled when its outermost chain is over
  bool disabled_ = false;
  ObjectRef engine_object_;   // (the object of the engine it is, once asked for: Runtime::engine_object)
  bool begun_ = false;
  bool ended_ = false;                // End Play has run (Runtime::end, remove)
};

/// Event delivered to graphs: type (e.g. "game.overlap"), optional filter
/// (the actor the event is about) and named arguments for the event's outputs.
struct Event {
  std::string type;
  ActorRef target = 0;                 // only instances whose Self is target (0 = every instance)
  bool level = false;                  // with a target: the level graph (Self = none) receives it too
  std::string key;                     // event-specific match (custom event name, key code, action...)
  std::vector<std::pair<std::string, Value>> args;
  const Value* arg(std::string_view name) const;
};

class Runtime {
 public:
  explicit Runtime(Host& host, const Library& lib = library());
  ~Runtime();
  Host& host() { return host_; }
  const Library& lib() const { return lib_; }
  /// Compiles and adds a graph. Errors from check() disable the instance and are reported. A Blueprint whose class the
  /// program has (blueprint_key: `keys`, given along while many are added) runs as it - not linked, not checked again.
  /// `key`: the key of its class, worked out where the program was built (game::ProgramBlueprint::key) - `graph` is then
  /// its class_shell, which runs only as that class (and the key is the library's in `keys` for those that use it).
  Instance* add(const Graph& graph, ActorRef self, std::string name, BlueprintKeys* keys = nullptr, u64 key = 0);
  /// The Blueprints of the project: where a Blueprint's libraries are found (Graph::uses). A
  /// Blueprint that uses libraries runs as one graph with them (logic::link).
  Blueprints blueprints;
  /// Takes the actor's Blueprint out - after its End Play.
  void remove(ActorRef self);
  void clear();
  /// Begin Play for instances that have not begun - a step of its own (its loop budget starts anew).
  void begin();
  /// Begin Play for the instances added since (an actor spawned now), within the step that runs: a graph that spawns in a
  /// loop does not get a fresh budget with every copy.
  void begin_added();
  /// End Play for every instance that has begun and not ended (play stops), in the order they were added.
  void end();
  /// One fixed step: latent actions, timers, state machine timers, Tick events.
  void tick(f32 dt);
  /// Raises an event (synchronously runs the handlers): the instances in the order they were added - a game's
  /// world adds the level's own graph first, then the Blueprints of its actors in the order of the level
  /// (game::GameWorld::start_logic), and those spawned later after them -, and in each instance its handlers of
  /// the event in the order of their node ids. Every tier keeps this order.
  void fire(const Event& e);
  /// Custom event by name on every instance (or on `target`'s).
  void call(std::string_view name, ActorRef target = 0, std::vector<std::pair<std::string, Value>> args = {});
  /// Call on Actor, for every tier: runs `function` of the Blueprint of `target` (0: the Level's)
  /// with `args` and gives `results` as `caller` declares that function - its outputs in their
  /// order, each of the declared type; the declared defaults where the target has no Blueprint,
  /// no such function or fewer outputs. The call is a chain of its own (it counts for how deep
  /// chains nest: at most 64, then the call is left out and reported), and a Blueprint that is in
  /// the middle of a call of that function has its own values back afterwards.
  void call_on(Instance& caller, std::string_view function, ActorHandle target, const std::vector<Value>& args, std::vector<Value>& results);
  /// The same into places the caller holds, one for each of its outputs (a Blueprint's class:
  /// BlueprintCore::func_call_on - no memory asked for where the target is a class too): gives how
  /// many of them hold an output of the declared function (the declared defaults where the call gave none).
  std::size_t call_on(Instance& caller, std::string_view function, ActorHandle target, std::span<const Value> args, std::span<Value> results);
  /// Get Variable on Actor: the variable `name` of the Blueprint of `target` as a value of `type` (what
  /// a variable of that type holds when nothing else is said - its zero - where the target has none:
  /// no such Blueprint, no such variable, one of a type that does not become `type`).
  Value get_on(const Instance& caller, std::string_view name, ActorHandle target, const TypeRef& type);
  /// The id an Actor of the Blueprint `caller` names in this runtime (kern/docs/project.md 7): true with its id (0: none - an empty
  /// Target, which means what the node says). False where it is of another world than the host's (Host::world): it
  /// names nothing here, not the actor of the same id - the host is told why, naming the Blueprint and `node`. The
  /// one check of every node that reaches another actor's Blueprint, in every tier.
  bool actor_here(std::string_view caller, ActorHandle a, std::string_view node, ActorRef& id);
  /// The runtime that runs the Blueprint of the Actor `a` (kern/docs/project.md 7) and its id there (0: none - an empty
  /// Target, which means what the node says, in this runtime): this one for an actor of its world, the runtime of the
  /// actor's world where the host reaches it (Host::world_runtime - a program reaches the worlds it runs). Null where
  /// none: the host is told why, naming the Blueprint `caller` and `node` - an actor of a world that does not run, or of
  /// a world this host does not reach. The one way of the nodes that reach another actor's Blueprint (Call on Actor, Get
  /// Variable on Actor, Has Blueprint, Call Event), in every tier. (What uses the actor in its world - the gameplay
  /// nodes, Engine Object of Blueprint, whose object names nothing outside its world - asks actor_here.)
  Runtime* runtime_of(std::string_view caller, ActorHandle a, std::string_view node, ActorRef& id);
  /// Has Blueprint and Call Event of a Blueprint (an Actor of it: runtime_of first).
  bool has_blueprint(const Instance& caller, ActorHandle target);
  void call(const Instance& caller, std::string_view name, ActorHandle target, std::vector<std::pair<std::string, Value>> args);
  /// The one way of Call on Actor, whoever calls: a Blueprint's node (call_on above, with the pins it
  /// declares) and the program's C++ (ActorBlueprint, with its own types) - in every tier. Runs
  /// `function` of the Blueprint of `target` (0: the Level's) with `args` to its end; `got`: what the
  /// function gives, as it gives it. False: the call gives nothing - the target has no Blueprint, one
  /// that does not run (disabled: it has errors or was stopped), none of that function, or calls on
  /// Blueprints nest more than 64 deep (it is reported, naming `caller`). A Blueprint that is in the
  /// middle of a call of that function has its own values back afterwards.
  bool call_on(ActorRef target, std::string_view function, const std::vector<Value>& args, std::vector<Value>& got, std::string_view caller);
  bool call_on_into(ActorRef target, std::string_view function, std::span<const Value> args, std::span<Value> got, std::size_t& given, std::string_view caller);
  /// The one way of Get Variable on Actor, whoever reads (get_on above, ActorBlueprint::get): the
  /// variable `name` of the Blueprint of `target` (0: the Level's) as that Blueprint holds it. False:
  /// the target has no Blueprint, no such variable, or one whose type does not become `as` (a number
  /// becomes a number, a value of an enum one of an enum, a struct a struct, a list a list of its kind:
  /// logic::convertible - which struct and which enum the reader means, it says by its own type).
  bool get_on(ActorRef target, std::string_view name, PinType as, Value& out);
  /// Has Blueprint: does `target` (0: the Level) have a Blueprint that runs - one without errors that
  /// has not been stopped? What Call on Actor and Get Variable on Actor reach when it has one.
  bool has_blueprint(ActorRef target);
  /// Engine Object of Blueprint: the object of the engine the Blueprint of `target` (0: the Level's) is as the
  /// interface `interface` (a name by the rule of the engine's names: "App", "ShaderExtension") - in the host's
  /// objects (Host::engine_objects), which own it; made once per Blueprint, the same every time
  /// (kern/docs/engine_object.md). None, and `why` says which: no Blueprint that runs there, it implements no
  /// interface or another one, the host has no objects of the engine, or this build has no adapter of the interface
  /// (engine_implement). What the engine is handed where it takes such an object (App::extensions).
  ObjectRef engine_object(ActorRef target, std::string_view interface, std::string& why);
  /// The same for the node (in every tier): what fails is told to the host - "<caller>: Engine Object of
  /// Blueprint: <why>" - and gives none.
  ObjectRef engine_object(const Instance& caller, ActorHandle target, std::string_view interface);
  /// For a Blueprint's class (NativeBlueprint): its node with the id `node` waits `seconds`; then
  /// the runtime runs it again (NativeBlueprint::run with `entry`) - the waits of every tier are
  /// kept and served in one place. cancel_waits: the node's waits are off.
  void wait(Instance& inst, u32 node, f64 seconds, int entry);
  void cancel_waits(Instance& inst, u32 node);
  Instance* find(ActorRef self);
  const std::vector<std::unique_ptr<Instance>>& instances() const { return instances_; }
  /// Node ids that ran recently (Studio flashes them while playing): instance name -> ids.
  struct Trace { std::string instance; u32 node = 0; f64 time = 0; };
  const std::vector<Trace>& trace() const { return trace_; }
  void clear_trace() { trace_.clear(); }
  bool tracing = false;
  /// The loop guard: loop passes in one step before the runtime assumes an endless loop. Loops are
  /// the one thing in a Blueprint without a fixed end (paths back, functions calling themselves
  /// and a tween played from its own Update are errors of the graph). Over the limit the loops of
  /// the chain end at once, the rest of the chain runs to its end, and then the Blueprint is
  /// stopped (disabled) and it is said - the same in every tier.
  u32 budget = 200000;
  /// May a loop of `inst` make another pass? (Counts it. False: the guard - the loop ends.)
  bool pass(Instance& inst);
  /// A call held an entry of a list of any length while its function could run handlers, and the list did not stay
  /// (its length - in a class also where its entries are): in C++ the reference would go nowhere. The run of `inst`
  /// stops as at the loop guard - its loops end, the chain runs to its end, the Blueprint is stopped - and it is said.
  void held_lost(Instance& inst);
  u64 executed() const { return executed_; }
  /// The host linked the native code of instance `id` (`function` = table index, < 0 failed).
  static void jit_ready(i32 id, i32 function);
  static Instance* instance_by_id(i32 id);
  /// Compile graphs to native code (on by default where the host can).
  bool jit = true;
  /// Run a Blueprint as its compiled C++ class where the binary has one (register_native_blueprint).
  /// Off: the interpreter (or the JIT) runs it - what the class is compared with.
  bool native = true;

 private:
  friend class Context;
  friend class Instance;
  struct Pending {                 // a suspended latent node
    Instance* inst = nullptr;
    int node = -1;
    f64 at = 0;                    // resume time
    int entry = 0;                 // entry passed back to the node
    u64 serial = 0;                // retriggering cancels older waits
  };
  enum class Chain : u8 { event, call, call_inside };  // what starts it (run_from)
  void run_from(Instance& inst, int node, int entry, Chain chain = Chain::event);
  void end_play(Instance& inst);   // (its End Play handlers, once - see end, remove)
  void enter_state(Instance& inst, std::size_t machine, u32 state);
  void check_transitions(Instance& inst, const std::string* event);
  void step_starts();              // a new step: the guard counts from zero
  void chain_ends(Instance& inst); // the outermost chain of a stopped Blueprint is over: it is disabled
  Host& host_;
  const Library& lib_;
  std::vector<std::unique_ptr<Instance>> instances_;
  std::vector<Pending> pending_;
  std::vector<Trace> trace_;
  u64 executed_ = 0, tick_start_ = 0, serial_ = 0;
  int depth_ = 0;
  int calls_ = 0;  // function calls that are running, one in another (at most kCallsDeep)
 public:
  /// How deep calls of a Blueprint's functions may nest in the interpreter and with the JIT
  /// (docs/blueprint_cpp.md): the call past it stops the chain and the Blueprint.
  static constexpr int kCallsDeep = 65536;
 private:
  i32 counters_[5] = {0, 200000, 0, 0, 0};     // shared with generated code: [0] nodes run, [1] the limit of loop
                                               // passes per step, [2] tracing, [3] loop passes this step, [4] a loop
                                               // of the running compiled chain was refused a pass
  bool run_compiled(Instance& inst, int node, int entry);
};

/// What a node function sees while it runs.
class Context {
 public:
  Context(Runtime& rt, Instance& inst, int node, int entry);
  Runtime& runtime() { return rt_; }
  Host& host() { return rt_.host_; }
  Instance& instance() { return inst_; }
  ActorRef self() const { return inst_.self_; }
  const Node& node() const { return *inst_.nodes_[node_].node; }
  /// A setting of the node. One it does not store is its definition's default (ParamDef::def):
  /// `fallback` is for settings the definition does not declare.
  std::string param(std::string_view key, std::string_view fallback = {}) const;
  /// Which exec input started the node (0 for the first, kResume after a latent wait).
  int entry() const { return entry_; }
  /// Data input by index among *all* inputs (exec inputs included) or by pin id.
  Value in(std::size_t index);
  Value in(std::string_view pin);
  bool in_bool(std::string_view pin) { return in(pin).as_bool(); }
  f64 in_number(std::string_view pin) { return in(pin).as_number(); }
  i64 in_int(std::string_view pin) { return in(pin).as_int(); }
  Vec3 in_vector(std::string_view pin) { return in(pin).as_vector(); }
  std::string in_text(std::string_view pin) { return in(pin).as_text(); }
  ActorHandle in_actor(std::string_view pin) { return in(pin).as_actor(); }
  /// An actor of the node's world as a Value: id 0 is none (of no world).
  Value actor(ActorRef id);
  /// The list entries of the node's path (the setting "path"): its index inputs, each read once,
  /// in the path's order - what Instance::place and Instance::change take.
  std::vector<i64> path();
  /// The place the node names under `prefix` (Instance::spot), its index inputs read here.
  Instance::Spot spot(std::string_view prefix);
  std::size_t input_count() const { return inst_.nodes_[node_].in.size(); }
  const PinDef& input(std::size_t i) const { return inst_.nodes_[node_].in[i]; }
  const PinDef& output(std::size_t i) const { return inst_.nodes_[node_].out[i]; }
  std::size_t node_outputs() const { return inst_.nodes_[node_].out.size(); }
  void out(std::string_view pin, Value v);
  void out(std::size_t index, Value v);
  /// A node of the engine that is a place of the engine binds it: its output `index` holds what the
  /// node was given (the place's key - Instance::Spot::bound), as it is, not a value of the pin's type.
  void bind(std::size_t index, std::vector<Value> in);
  /// Exec output ordinal by pin id (for returning from run()).
  int exec(std::string_view pin) const;
  NodeState& state() { return inst_.nodes_[node_].state; }
  /// State slot k (0..3) of this node: shared with generated code (loops, gates, flip flops).
  f64& slot(int k) { return inst_.slots_[static_cast<std::size_t>(inst_.node_slot(node_) + k)]; }
  /// Latent: resume this node after `seconds` with entry kResume (or `entry`).
  int wait(f64 seconds, int entry = kResume);
  /// Cancels this node's pending waits (Retriggerable Delay).
  void cancel_waits();
  /// After the current chain ends, continue at this node's exec output (Sequence, loops).
  void then(int exec_output);
  /// A loop's next pass: re-enter this node with `entry` once the chain started by the return
  /// value (the body) finishes. False: the loop guard refuses the pass (Runtime::budget) - the
  /// loop ends, the node goes on at Completed.
  bool loop_back(int entry);
  static constexpr int kResume = 1000;

 private:
  friend class Runtime;
  friend class Instance;
  Runtime& rt_;
  Instance& inst_;
  int node_;
  int entry_;
  std::vector<std::pair<int, int>> continuations_;  // (node, entry) to run after the chain, LIFO
  bool compiled_ = false;                           // continuations go to the instance's stack
  Value pull(int node, int pin);
};

}  // namespace kern::logic
