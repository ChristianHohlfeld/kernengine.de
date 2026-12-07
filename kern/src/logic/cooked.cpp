// Cooked graphs (kern/logic/cooked.h): every field of a graph, in the order the structs declare them.
#include "kern/logic/cooked.h"

#include <cstring>

namespace kern::logic {

u8 CookedReader::byte() {
  if (!ok_ || at_ == end_) return fail(), 0;
  return static_cast<u8>(*at_++);
}

u64 CookedReader::number() {
  u64 v = 0;
  for (int shift = 0; shift < 64; shift += 7) {
    const u8 b = byte();
    if (!ok_) return 0;
    v |= static_cast<u64>(b & 0x7f) << shift;
    if (!(b & 0x80)) return v;
  }
  return fail(), 0;   // (more than ten bytes: no number)
}

u32 CookedReader::count() {
  const u64 n = number();
  if (!ok_ || n > static_cast<u64>(end_ - at_) || n > 0xffffffffu) return fail(), 0;   // (each entry is a byte at least)
  return static_cast<u32>(n);
}

u32 CookedReader::bits32() {
  if (!ok_ || end_ - at_ < 4) return fail(), 0;
  u32 v;
  std::memcpy(&v, at_, 4);
  at_ += 4;
  return v;
}

u64 CookedReader::bits64() {
  if (!ok_ || end_ - at_ < 8) return fail(), 0;
  u64 v;
  std::memcpy(&v, at_, 8);
  at_ += 8;
  return v;
}

std::string CookedReader::text() {
  const u32 n = count();
  if (!ok_) return {};
  std::string s(at_, n);
  at_ += n;
  return s;
}

void cook_number(u64 v, std::string& out) {
  while (v >= 0x80) {
    out += static_cast<char>((v & 0x7f) | 0x80);
    v >>= 7;
  }
  out += static_cast<char>(v);
}

void cook_text(std::string_view s, std::string& out) {
  cook_number(s.size(), out);
  out.append(s);
}

namespace {
void bits32(u32 v, std::string& out) { out.append(reinterpret_cast<const char*>(&v), 4); }
void bits64(u64 v, std::string& out) { out.append(reinterpret_cast<const char*>(&v), 8); }
void cook_f32(f32 v, std::string& out) { u32 b; std::memcpy(&b, &v, 4); bits32(b, out); }
f32 read_f32(CookedReader& in) { const u32 b = in.bits32(); f32 v; std::memcpy(&v, &b, 4); return v; }
void cook_bool(bool v, std::string& out) { out += static_cast<char>(v ? 1 : 0); }
bool read_bool(CookedReader& in) {
  const u8 b = in.byte();
  if (b > 1) in.fail();
  return b == 1;
}
u32 read_u32(CookedReader& in) {
  const u64 v = in.number();
  if (v > 0xffffffffu) in.fail();
  return static_cast<u32>(v);
}
PinType read_pin_type(CookedReader& in) {
  const u8 b = in.byte();
  if (b >= static_cast<u8>(PinType::count)) in.fail();
  return in.ok() ? static_cast<PinType>(b) : kFloat;
}
void cook_pin_type(PinType t, std::string& out) { out += static_cast<char>(static_cast<u8>(t)); }
void cook_texts(const std::vector<std::string>& v, std::string& out) {
  cook_number(v.size(), out);
  for (const std::string& s : v) cook_text(s, out);
}
std::vector<std::string> read_texts(CookedReader& in) {
  std::vector<std::string> v(in.count());
  for (std::string& s : v) s = in.text();
  return v;
}
/// A list of `T`: its length, then each (cook / read: one entry).
template <class T, class Cook>
void cook_list(const std::vector<T>& v, std::string& out, Cook cook) {
  cook_number(v.size(), out);
  for (const T& x : v) cook(x, out);
}
template <class T, class Read>
bool read_list(CookedReader& in, std::vector<T>& v, Read read) {
  v.resize(in.count());
  for (T& x : v)
    if (!read(in, x)) return in.fail();
  return in.ok();
}

enum class JsonTag : u8 { null, no, yes, number, text, list, object };

void cook_pin(const FunctionPin& p, std::string& out) {
  cook_text(p.name, out);
  cook_pin_type(p.type, out);
  cook_json(p.value, out);
  cook_text(p.of, out);
  cook_number(p.count, out);
  cook_bool(p.ref, out);
  cook_bool(p.constant, out);
}
bool read_pin(CookedReader& in, FunctionPin& p) {
  p.name = in.text();
  p.type = read_pin_type(in);
  if (!read_cooked_json(in, p.value)) return false;
  p.of = in.text();
  p.count = read_u32(in);
  p.ref = read_bool(in);
  p.constant = read_bool(in);
  return in.ok();
}
}  // namespace

void cook_json(const json::Value& v, std::string& out) {
  switch (v.type()) {
    case json::Type::null: out += static_cast<char>(JsonTag::null); return;
    case json::Type::boolean: out += static_cast<char>(v.as_bool() ? JsonTag::yes : JsonTag::no); return;
    case json::Type::number: {
      out += static_cast<char>(JsonTag::number);
      const f64 n = v.as_number();
      u64 b;
      std::memcpy(&b, &n, 8);
      bits64(b, out);
      return;
    }
    case json::Type::string: out += static_cast<char>(JsonTag::text); cook_text(v.as_string(), out); return;
    case json::Type::array:
      out += static_cast<char>(JsonTag::list);
      cook_number(v.items().size(), out);
      for (const json::Value& x : v.items()) cook_json(x, out);
      return;
    case json::Type::object:
      out += static_cast<char>(JsonTag::object);
      cook_number(v.members().size(), out);
      for (const auto& [key, x] : v.members()) {
        cook_text(key, out);
        cook_json(x, out);
      }
      return;
  }
}

bool read_cooked_json(CookedReader& in, json::Value& out) {
  const u8 tag = in.byte();
  if (!in.ok()) return false;
  switch (static_cast<JsonTag>(tag)) {
    case JsonTag::null: out = json::Value(); return true;
    case JsonTag::no: out = json::Value(false); return true;
    case JsonTag::yes: out = json::Value(true); return true;
    case JsonTag::number: {
      const u64 b = in.bits64();
      f64 n;
      std::memcpy(&n, &b, 8);
      out = json::Value(n);
      return in.ok();
    }
    case JsonTag::text: out = json::Value(in.text()); return in.ok();
    case JsonTag::list: {
      out = json::Value::array();
      std::vector<json::Value>& items = out.items();
      items.resize(in.count());
      for (json::Value& x : items)
        if (!read_cooked_json(in, x)) return false;
      return in.ok();
    }
    case JsonTag::object: {
      out = json::Value::object();
      std::vector<json::Value::Member>& members = out.members();
      members.resize(in.count());
      for (auto& [key, x] : members) {
        key = in.text();
        if (!read_cooked_json(in, x)) return false;
      }
      return in.ok();
    }
  }
  return in.fail();
}

void cook_graph(const Graph& g, std::string& out) {
  cook_list(g.nodes, out, [](const Node& n, std::string& o) {
    cook_number(n.id, o);
    cook_text(n.type, o);
    cook_f32(n.x, o);
    cook_f32(n.y, o);
    cook_list(n.values, o, [](const std::pair<std::string, json::Value>& v, std::string& p) { cook_text(v.first, p); cook_json(v.second, p); });
    cook_list(n.params, o, [](const std::pair<std::string, std::string>& v, std::string& p) { cook_text(v.first, p); cook_text(v.second, p); });
    cook_text(n.comment, o);
  });
  cook_list(g.links, out, [](const Link& l, std::string& o) {
    cook_number(l.from, o);
    cook_text(l.out, o);
    cook_number(l.to, o);
    cook_text(l.in, o);
  });
  cook_list(g.variables, out, [](const Variable& v, std::string& o) {
    cook_text(v.name, o);
    cook_pin_type(v.type, o);
    cook_json(v.value, o);
    cook_text(v.help, o);
    cook_text(v.of, o);
    cook_number(v.count, o);
    cook_bool(v.constant, o);
    cook_text(v.from, o);
  });
  cook_list(g.machines, out, [](const StateMachine& m, std::string& o) {
    cook_number(m.id, o);
    cook_text(m.name, o);
    cook_list(m.states, o, [](const State& s, std::string& p) {
      cook_number(s.id, p);
      cook_text(s.name, p);
      cook_f32(s.x, p);
      cook_f32(s.y, p);
      cook_bool(s.initial, p);
    });
    cook_list(m.transitions, o, [](const Transition& t, std::string& p) {
      cook_number(t.id, p);
      cook_number(t.from, p);
      cook_number(t.to, p);
      p += static_cast<char>(static_cast<u8>(t.trigger));
      cook_text(t.event, p);
      cook_f32(t.seconds, p);
      cook_text(t.variable, p);
      cook_text(t.label, p);
    });
  });
  cook_list(g.functions, out, [](const Function& f, std::string& o) {
    cook_text(f.name, o);
    cook_list(f.inputs, o, cook_pin);
    cook_list(f.outputs, o, cook_pin);
    cook_list(f.locals, o, cook_pin);
    cook_bool(f.pure, o);
    cook_bool(f.overrides, o);
    cook_bool(f.external, o);
    cook_text(f.remote, o);
    cook_text(f.from, o);
    cook_text(f.exported, o);
    cook_text(f.wire, o);
    cook_number(static_cast<u32>(f.job), o);   // (-1: none - as its u32)
    cook_text(f.help, o);
  });
  cook_list(g.enums, out, [](const EnumType& e, std::string& o) {
    cook_text(e.name, o);
    cook_texts(e.values, o);
    cook_text(e.help, o);
    cook_bool(e.project, o);
    cook_text(e.from, o);
  });
  cook_list(g.structs, out, [](const StructType& t, std::string& o) {
    cook_text(t.name, o);
    cook_list(t.fields, o, [](const StructField& f, std::string& p) {
      cook_text(f.name, p);
      cook_pin_type(f.type.type, p);
      cook_text(f.type.of, p);
      cook_number(f.type.count, p);
      cook_json(f.value, p);
    });
    cook_text(t.help, o);
    cook_bool(t.project, o);
    cook_text(t.from, o);
    cook_bool(t.by_name, o);
  });
  cook_list(g.comments, out, [](const CommentBox& c, std::string& o) {
    cook_number(c.id, o);
    cook_f32(c.x, o);
    cook_f32(c.y, o);
    cook_f32(c.w, o);
    cook_f32(c.h, o);
    cook_text(c.text, o);
    cook_number(c.color, o);
  });
  cook_number(g.next_id, out);
  cook_bool(g.library, out);
  cook_texts(g.uses, out);
  cook_text(g.implements, out);
}

bool read_cooked_graph(CookedReader& in, Graph& g) {
  g = Graph();
  read_list(in, g.nodes, [](CookedReader& i, Node& n) {
    n.id = read_u32(i);
    n.type = i.text();
    n.x = read_f32(i);
    n.y = read_f32(i);
    read_list(i, n.values, [](CookedReader& j, std::pair<std::string, json::Value>& v) { v.first = j.text(); return read_cooked_json(j, v.second); });
    read_list(i, n.params, [](CookedReader& j, std::pair<std::string, std::string>& v) { v.first = j.text(); v.second = j.text(); return j.ok(); });
    n.comment = i.text();
    return i.ok();
  });
  read_list(in, g.links, [](CookedReader& i, Link& l) {
    l.from = read_u32(i);
    l.out = i.text();
    l.to = read_u32(i);
    l.in = i.text();
    return i.ok();
  });
  read_list(in, g.variables, [](CookedReader& i, Variable& v) {
    v.name = i.text();
    v.type = read_pin_type(i);
    if (!read_cooked_json(i, v.value)) return false;
    v.help = i.text();
    v.of = i.text();
    v.count = read_u32(i);
    v.constant = read_bool(i);
    v.from = i.text();
    return i.ok();
  });
  read_list(in, g.machines, [](CookedReader& i, StateMachine& m) {
    m.id = read_u32(i);
    m.name = i.text();
    read_list(i, m.states, [](CookedReader& j, State& s) {
      s.id = read_u32(j);
      s.name = j.text();
      s.x = read_f32(j);
      s.y = read_f32(j);
      s.initial = read_bool(j);
      return j.ok();
    });
    read_list(i, m.transitions, [](CookedReader& j, Transition& t) {
      t.id = read_u32(j);
      t.from = read_u32(j);
      t.to = read_u32(j);
      const u8 trigger = j.byte();
      if (trigger > static_cast<u8>(TriggerKind::automatic)) return j.fail();
      t.trigger = static_cast<TriggerKind>(trigger);
      t.event = j.text();
      t.seconds = read_f32(j);
      t.variable = j.text();
      t.label = j.text();
      return j.ok();
    });
    return i.ok();
  });
  read_list(in, g.functions, [](CookedReader& i, Function& f) {
    f.name = i.text();
    read_list(i, f.inputs, read_pin);
    read_list(i, f.outputs, read_pin);
    read_list(i, f.locals, read_pin);
    f.pure = read_bool(i);
    f.overrides = read_bool(i);
    f.external = read_bool(i);
    f.remote = i.text();
    f.from = i.text();
    f.exported = i.text();
    f.wire = i.text();
    f.job = static_cast<i32>(read_u32(i));
    f.help = i.text();
    return i.ok();
  });
  read_list(in, g.enums, [](CookedReader& i, EnumType& e) {
    e.name = i.text();
    e.values = read_texts(i);
    e.help = i.text();
    e.project = read_bool(i);
    e.from = i.text();
    return i.ok();
  });
  read_list(in, g.structs, [](CookedReader& i, StructType& t) {
    t.name = i.text();
    read_list(i, t.fields, [](CookedReader& j, StructField& f) {
      f.name = j.text();
      f.type.type = read_pin_type(j);
      f.type.of = j.text();
      f.type.count = read_u32(j);
      return read_cooked_json(j, f.value);
    });
    t.help = i.text();
    t.project = read_bool(i);
    t.from = i.text();
    t.by_name = read_bool(i);
    return i.ok();
  });
  read_list(in, g.comments, [](CookedReader& i, CommentBox& c) {
    c.id = read_u32(i);
    c.x = read_f32(i);
    c.y = read_f32(i);
    c.w = read_f32(i);
    c.h = read_f32(i);
    c.text = i.text();
    c.color = read_u32(i);
    return i.ok();
  });
  g.next_id = read_u32(in);
  g.library = read_bool(in);
  g.uses = read_texts(in);
  g.implements = in.text();
  return in.ok();
}

}  // namespace kern::logic
