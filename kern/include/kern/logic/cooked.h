#pragma once
// A Blueprint as the build cooks it: its graph as bytes that are read back without JSON - every field of it, exactly as
// it is held once it was read (graph_from_level_json, hold_engine: what it holds of the engine's libraries too). What a
// level or a project holds stays its JSON; the build of a program cooks what it carries (kern/game/project.h
// cook_blueprints, tools/blueprint_cpp --cook), so that the program does not read JSON, nor the engine's libraries, to
// have its Blueprints. Bytes that do not read - cut short, of another version, a value of no type - are refused, never
// read half.
//
//   std::string bytes;
//   cook_graph(g, bytes);                     // appends
//   CookedReader in(bytes);
//   Graph back;
//   bool ok = read_cooked_graph(in, back);    // back is g, field by field
#include <string>
#include <string_view>

#include "kern/core/json.h"
#include "kern/logic/logic.h"

namespace kern::logic {

/// Reads cooked bytes from the front; once a read fails, every read after it fails too (ok()).
class CookedReader {
 public:
  explicit CookedReader(std::string_view bytes) : at_(bytes.data()), end_(bytes.data() + bytes.size()) {}
  bool ok() const { return ok_; }
  bool done() const { return at_ == end_; }
  u8 byte();
  u64 number();   // (unsigned, 7 bits a byte)
  u32 count();    // (a number that fits u32 and is no more than the bytes left: the length of a list, of a text)
  u32 bits32();
  u64 bits64();
  std::string text();
  bool fail() { ok_ = false; at_ = end_; return false; }

 private:
  const char* at_;
  const char* end_;
  bool ok_ = true;
};

/// Appends the cooked bytes of a number (7 bits a byte), a text (its length, then its bytes), a JSON value.
void cook_number(u64 v, std::string& out);
void cook_text(std::string_view s, std::string& out);
void cook_json(const json::Value& v, std::string& out);
bool read_cooked_json(CookedReader& in, json::Value& out);

/// Appends the cooked bytes of `g`: every field of it.
void cook_graph(const Graph& g, std::string& out);
/// Reads a graph cook_graph wrote, from the front of `in`. False: the bytes are no cooked graph (in.ok() is false).
bool read_cooked_graph(CookedReader& in, Graph& out);

}  // namespace kern::logic
