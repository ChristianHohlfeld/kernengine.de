// The calibration file of the replica's runtime (/etc/robot/feetech-ft5/hd1910-calibration.toml): read as the TOML
// it is, in whichever form a runtime wrote it, written as the replica's Studio writes it (software/studio/studio/
// commit.py render_calibration), and the conversion between a register reading and the model's radians.
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cctype>
#include <cstring>
#include <vector>

#include "kern/robot/robot.h"

namespace kern::robot {

const char* const kJointNames[kJoints] = {
    "left_hip_yaw", "left_hip_roll", "left_hip_pitch", "left_knee", "left_ankle",
    "neck_pitch", "head_pitch", "head_yaw", "head_roll", "mouth",
    "right_hip_yaw", "right_hip_roll", "right_hip_pitch", "right_knee", "right_ankle",
};

namespace {
using json::Value;
constexpr f64 kTau = 6.283185307179586476925;

/// Python's repr() of a float: the shortest digits that read back the same, fixed from 1e-4 to 1e16,
/// otherwise d.ddde-XX; an integral value keeps its ".0".
std::string py_repr(f64 v) {
  if (std::isnan(v)) return "nan";
  if (std::isinf(v)) return v < 0 ? "-inf" : "inf";
  if (v == 0) return std::signbit(v) ? "-0.0" : "0.0";
  char buf[64];
  auto res = std::to_chars(buf, buf + sizeof buf, v, std::chars_format::scientific);
  std::string s(buf, res.ptr);
  const std::size_t epos = s.find('e');
  std::string mant = s.substr(0, epos);
  const i32 exp = std::atoi(s.c_str() + epos + 1);
  bool neg = false;
  if (mant[0] == '-') { neg = true; mant.erase(0, 1); }
  std::string digits;
  for (char c : mant) if (c != '.') digits += c;
  while (digits.size() > 1 && digits.back() == '0') digits.pop_back();
  std::string out;
  if (exp < -4 || exp >= 16) {
    out = digits.substr(0, 1);
    if (digits.size() > 1) out += "." + digits.substr(1);
    char e[16];
    std::snprintf(e, sizeof e, "e%c%02d", exp < 0 ? '-' : '+', exp < 0 ? -exp : exp);
    out += e;
  } else if (exp < 0) {
    out = "0." + std::string(static_cast<std::size_t>(-exp - 1), '0') + digits;
  } else if (static_cast<i32>(digits.size()) <= exp + 1) {
    out = digits + std::string(static_cast<std::size_t>(exp + 1 - static_cast<i32>(digits.size())), '0') + ".0";
  } else {
    out = digits.substr(0, static_cast<std::size_t>(exp + 1)) + "." + digits.substr(static_cast<std::size_t>(exp + 1));
  }
  return neg ? "-" + out : out;
}

/// TOML as far as a calibration file goes (toml.io 1.0): comments, tables and arrays of tables, bare, quoted and
/// dotted keys, strings (basic and literal, on one line or between three quotes), numbers, booleans, arrays over
/// several lines, inline tables. A date or time is kept as its word. The document becomes one Value: the same file
/// whether a runtime wrote `[[joints]]` blocks or `"joints" = [{ ... }, ...]` on one line - both are this TOML.
class Toml {
 public:
  explicit Toml(std::string_view text) : s_(text) {}

  bool parse(Value& root, std::string& error) {
    root = Value::object();
    Value* table = &root;
    while (true) {
      blank_lines();
      if (at_ >= s_.size()) return true;
      if (s_[at_] == '[') {
        const bool list = at_ + 1 < s_.size() && s_[at_ + 1] == '[';
        at_ += list ? 2 : 1;
        std::vector<std::string> path;
        if (!key_path(path)) return fail(error);
        spaces();
        if (!take(']') || (list && !take(']'))) { why_ = list ? "a table list's header ends with ]]" : "a table's header ends with ]"; return fail(error); }
        table = &root;
        for (std::size_t k = 0; k < path.size(); ++k) {
          const bool last = k + 1 == path.size();
          Value* next = table->find(path[k]);
          if (last && list) {
            if (!next) next = &table->set(path[k], Value::array());
            if (!next->is_array()) { why_ = "'" + path[k] + "' is not a list of tables"; return fail(error); }
            next->push(Value::object());
            table = &next->items().back();
          } else {
            if (!next) next = &table->set(path[k], Value::object());
            if (next->is_array() && !next->items().empty()) next = &next->items().back();   // ([[a]] then [a.b]: the last a)
            if (!next->is_object()) { why_ = "'" + path[k] + "' is not a table"; return fail(error); }
            table = next;
          }
        }
        if (!line_end()) return fail(error);
        continue;
      }
      if (!key_value(*table) || !line_end()) return fail(error);
    }
  }

 private:
  bool fail(std::string& error) { error = "line " + std::to_string(line_) + ": " + why_; return false; }
  void spaces() { while (at_ < s_.size() && (s_[at_] == ' ' || s_[at_] == '\t')) ++at_; }
  bool take(char c) { if (at_ < s_.size() && s_[at_] == c) { ++at_; return true; } return false; }
  void comment() { if (at_ < s_.size() && s_[at_] == '#') while (at_ < s_.size() && s_[at_] != '\n') ++at_; }
  bool newline() {
    if (at_ < s_.size() && s_[at_] == '\r') ++at_;
    if (at_ < s_.size() && s_[at_] == '\n') { ++at_; ++line_; return true; }
    return false;
  }
  /// Spaces, comments and line ends: between a document's lines and between an array's values.
  void blank_lines() {
    while (true) {
      spaces();
      comment();
      if (!newline()) return;
    }
  }
  /// What may follow a line's value: nothing but spaces and a comment.
  bool line_end() {
    spaces();
    comment();
    if (at_ >= s_.size() || newline()) return true;
    why_ = "unexpected '" + std::string(1, s_[at_]) + "' after the value";
    return false;
  }
  bool key_path(std::vector<std::string>& path) {
    while (true) {
      spaces();
      std::string key;
      if (at_ < s_.size() && (s_[at_] == '"' || s_[at_] == '\'')) {
        if (!string(key)) return false;
      } else {
        const std::size_t from = at_;
        while (at_ < s_.size() && (std::isalnum(static_cast<unsigned char>(s_[at_])) || s_[at_] == '_' || s_[at_] == '-')) ++at_;
        if (at_ == from) { why_ = "expected a key"; return false; }
        key = std::string(s_.substr(from, at_ - from));
      }
      path.push_back(std::move(key));
      spaces();
      if (!take('.')) return true;
    }
  }
  bool key_value(Value& table) {
    std::vector<std::string> path;
    if (!key_path(path)) return false;
    if (!take('=')) { why_ = "expected key = value"; return false; }
    Value* into = &table;
    for (std::size_t k = 0; k + 1 < path.size(); ++k) {
      Value* next = into->find(path[k]);
      if (!next) next = &into->set(path[k], Value::object());
      if (!next->is_object()) { why_ = "'" + path[k] + "' is not a table"; return false; }
      into = next;
    }
    if (into->has(path.back())) { why_ = "'" + path.back() + "' is set twice"; return false; }
    Value v;
    if (!value(v, 0)) return false;
    into->set(path.back(), std::move(v));
    return true;
  }
  bool value(Value& out, i32 depth) {
    spaces();
    if (at_ >= s_.size()) { why_ = "expected a value"; return false; }
    if (depth > 32) { why_ = "nested too deep"; return false; }
    const char c = s_[at_];
    if (c == '"' || c == '\'') {
      std::string text;
      if (!string(text)) return false;
      out = Value(std::move(text));
      return true;
    }
    if (c == '[') {
      ++at_;
      out = Value::array();
      while (true) {
        blank_lines();
        if (take(']')) return true;
        Value item;
        if (!value(item, depth + 1)) return false;
        out.push(std::move(item));
        blank_lines();
        if (take(',')) continue;
        if (take(']')) return true;
        why_ = at_ >= s_.size() ? "a list that does not end (] is missing)" : "expected , or ] in a list";
        return false;
      }
    }
    if (c == '{') {
      ++at_;
      out = Value::object();
      spaces();
      if (take('}')) return true;
      while (true) {
        if (!key_value(out)) return false;
        spaces();
        if (take(',')) continue;
        if (take('}')) return true;
        why_ = "expected , or } in an inline table";
        return false;
      }
    }
    const std::size_t from = at_;
    while (at_ < s_.size() && !std::strchr(" \t\r\n,]}#", s_[at_])) ++at_;
    const std::string word(s_.substr(from, at_ - from));
    if (word.empty()) { why_ = "expected a value"; return false; }
    if (word == "true") { out = Value(true); return true; }
    if (word == "false") { out = Value(false); return true; }
    std::string digits;
    for (char d : word) if (d != '_') digits += d;
    char* end = nullptr;
    const bool based = digits.size() > 2 && digits[0] == '0' && (digits[1] == 'x' || digits[1] == 'o' || digits[1] == 'b');
    const f64 n = based ? static_cast<f64>(std::strtoll(digits.c_str() + 2, &end, digits[1] == 'x' ? 16 : digits[1] == 'o' ? 8 : 2)) : std::strtod(digits.c_str(), &end);
    if (end && *end == 0 && (std::isdigit(static_cast<unsigned char>(digits.back())) || digits == "inf" || digits == "+inf" || digits == "-inf" || digits == "nan" || digits == "+nan" || digits == "-nan" || based))
      out = Value(n);
    else
      out = Value(word);   // (a date, a time: not a calibration's - kept as written)
    return true;
  }
  static void utf8(u32 cp, std::string& out) {
    if (cp < 0x80) out += static_cast<char>(cp);
    else if (cp < 0x800) { out += static_cast<char>(0xC0 | cp >> 6); out += static_cast<char>(0x80 | (cp & 0x3F)); }
    else if (cp < 0x10000) { out += static_cast<char>(0xE0 | cp >> 12); out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F)); out += static_cast<char>(0x80 | (cp & 0x3F)); }
    else { out += static_cast<char>(0xF0 | cp >> 18); out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F)); out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F)); out += static_cast<char>(0x80 | (cp & 0x3F)); }
  }
  bool string(std::string& out) {
    const char q = s_[at_];
    const bool basic = q == '"';
    const bool three = s_.substr(at_, 3) == std::string(3, q);
    at_ += three ? 3 : 1;
    if (three) newline();   // (a line end right after the opening quotes is not part of the string)
    while (at_ < s_.size()) {
      const char c = s_[at_];
      if (three ? s_.substr(at_, 3) == std::string(3, q) : c == q) {
        at_ += three ? 3 : 1;
        while (three && at_ < s_.size() && s_[at_] == q) { out += q; ++at_; }   // (up to two quotes before the closing three)
        return true;
      }
      if (c == '\n' || c == '\r') {
        if (!three) break;
        if (c == '\n') ++line_;
        out += c;
        ++at_;
        continue;
      }
      if (basic && c == '\\') {
        ++at_;
        if (at_ >= s_.size()) break;
        const char e = s_[at_++];
        if (e == 'b') out += '\b';
        else if (e == 't') out += '\t';
        else if (e == 'n') out += '\n';
        else if (e == 'f') out += '\f';
        else if (e == 'r') out += '\r';
        else if (e == '"' || e == '\\') out += e;
        else if (e == 'u' || e == 'U') {
          const std::size_t n = e == 'u' ? 4 : 8;
          u32 cp = 0;
          if (at_ + n > s_.size()) { why_ = "a \\" + std::string(1, e) + " escape is cut off"; return false; }
          for (std::size_t k = 0; k < n; ++k) {
            const char h = s_[at_++];
            if (!std::isxdigit(static_cast<unsigned char>(h))) { why_ = "a \\" + std::string(1, e) + " escape takes hex digits"; return false; }
            cp = cp * 16 + static_cast<u32>(std::isdigit(static_cast<unsigned char>(h)) ? h - '0' : (h | 0x20) - 'a' + 10);
          }
          if (cp > 0x10FFFF || (cp >= 0xD800 && cp < 0xE000)) { why_ = "a \\" + std::string(1, e) + " escape that is no character"; return false; }
          utf8(cp, out);
        } else if (three && (e == '\n' || e == '\r' || e == ' ' || e == '\t')) {   // (a line that goes on: the white space up to the next text is dropped)
          --at_;
          while (at_ < s_.size() && std::strchr(" \t\r\n", s_[at_])) { if (s_[at_] == '\n') ++line_; ++at_; }
        } else { why_ = std::string("unknown escape \\") + e; return false; }
        continue;
      }
      out += c;
      ++at_;
    }
    why_ = "a string that does not end";
    return false;
  }

  std::string_view s_;
  std::size_t at_ = 0;
  i32 line_ = 1;
  std::string why_;
};
}  // namespace

Calibration Calibration::factory() {
  Calibration c;
  for (i32 i = 0; i < kJoints; ++i) {
    JointCalibration j;
    j.name = kJointNames[i];
    j.id = kJointIds[i];
    c.joints.push_back(j);
  }
  return c;
}

const JointCalibration* Calibration::joint(u8 id) const {
  for (const JointCalibration& j : joints) if (j.id == id) return &j;
  return nullptr;
}

bool parse_calibration(std::string_view text, Calibration& out, std::string* error) {
  auto fail = [&](const std::string& why) { if (error) *error = why; return false; };
  Value doc;
  std::string why;
  if (!Toml(text).parse(doc, why)) return fail(why);
  Calibration c;
  c.joints.clear();
  // (a key that is not there keeps its default, as for the runtime that reads this file; keys of other runtimes and
  // their tables - imu_bus_protocol, [imu_mounts.*] - are theirs)
  auto flag = [&](const Value& in, const char* key, bool& into) {
    const Value* v = in.find(key);
    if (v && !v->is_bool()) return false;
    if (v) into = v->as_bool();
    return true;
  };
  auto finite = [](const Value* v) { return v && v->is_number() && std::isfinite(v->as_number()); };
  if (!flag(doc, "motion_enabled", c.motion_enabled)) return fail("motion_enabled: true or false");
  if (!flag(doc, "imu_mount_verified", c.imu_mount_verified)) return fail("imu_mount_verified: true or false");
  if (!flag(doc, "units_verified", c.units_verified)) return fail("units_verified: true or false");
  if (const Value* v = doc.find("current_ma_per_count")) {
    if (!finite(v)) return fail("current_ma_per_count: a number");
    c.current_ma_per_count = v->as_number();
  }
  if (const Value* q = doc.find("imu_mount_quat")) {
    if (!q->is_array() || q->size() != 4) return fail("imu_mount_quat: [w, x, y, z], four numbers");
    for (std::size_t k = 0; k < 4; ++k) {
      if (!finite(&(*q)[k])) return fail("imu_mount_quat: [w, x, y, z], four numbers");
      c.imu_mount_quat[k] = (*q)[k].as_number();
    }
  }
  const Value* joints = doc.find("joints");
  if (joints && !joints->is_array()) return fail("joints: a list of tables ([[joints]])");
  const std::size_t count = joints ? joints->size() : 0;
  for (std::size_t i = 0; i < count; ++i) {
    const Value& t = (*joints)[i];
    JointCalibration j;
    auto bad = [&](const std::string& what) { return fail("joint " + std::to_string(i + 1) + (j.name.empty() ? "" : " (" + j.name + ")") + ": " + what); };
    if (!t.is_object()) return bad("a table");
    if (const Value* v = t.find("name")) {
      if (!v->is_string()) return bad("name: a string");
      j.name = v->as_string();
    }
    auto whole = [&](const char* key, f64& n) { const Value* v = t.find(key); if (!v) return 0; n = v->as_number(); return finite(v) && n == std::floor(n) ? 1 : -1; };
    f64 n = 0;
    if (const i32 got = whole("id", n)) {
      if (got < 0 || n < 0 || n >= 254 || n == kImuId) return bad("id: an integer below 254, not 200");
      j.id = static_cast<u8>(n);
    }
    if (const i32 got = whole("zero_raw", n)) {
      if (got < 0 || n < 0 || n > 4095) return bad("zero_raw: 0-4095");
      j.zero_raw = static_cast<i32>(n);
    }
    if (const i32 got = whole("direction", n)) {
      if (got < 0 || (n != 1 && n != -1)) return bad("direction: 1 or -1");
      j.direction = static_cast<i32>(n);
    }
    if (!flag(t, "calibrated", j.calibrated)) return bad("calibrated: true or false");
    if (const Value* v = t.find("min_rad")) {
      if (!finite(v)) return bad("min_rad: a number");
      j.min_rad = v->as_number();
      j.has_limits = true;
    }
    if (const Value* v = t.find("max_rad")) {
      if (!finite(v)) return bad("max_rad: a number");
      j.max_rad = v->as_number();
      j.has_limits = true;
    }
    c.joints.push_back(std::move(j));
  }
  if (static_cast<i32>(c.joints.size()) != kJoints) return fail("the file has " + std::to_string(c.joints.size()) + " joints, 15 expected");
  for (i32 i = 0; i < kJoints; ++i)
    if (c.joints[i].name != kJointNames[i]) return fail("joint " + std::to_string(i + 1) + " must be " + kJointNames[i]);
  out = std::move(c);
  return true;
}

std::string format_calibration(const Calibration& c) {
  auto b = [](bool v) { return std::string(v ? "true" : "false"); };
  std::string s;
  s += "motion_enabled = " + b(c.motion_enabled) + "\n";
  s += "imu_mount_verified = " + b(c.imu_mount_verified) + "\n";
  s += "imu_mount_quat = [" + py_repr(c.imu_mount_quat[0]) + ", " + py_repr(c.imu_mount_quat[1]) + ", " + py_repr(c.imu_mount_quat[2]) + ", " + py_repr(c.imu_mount_quat[3]) + "]\n";
  s += "current_ma_per_count = " + py_repr(c.current_ma_per_count) + "\n";
  s += "units_verified = " + b(c.units_verified) + "\n";
  for (const JointCalibration& j : c.joints) {
    s += "\n[[joints]]\n";
    s += "name = \"" + j.name + "\"\n";
    s += "id = " + std::to_string(j.id) + "\n";
    s += "zero_raw = " + std::to_string(j.zero_raw) + "\n";
    s += "direction = " + std::to_string(j.direction) + "\n";
    s += "calibrated = " + b(j.calibrated) + "\n";
    if (j.has_limits) {
      s += "min_rad = " + py_repr(j.min_rad) + "\n";
      s += "max_rad = " + py_repr(j.max_rad) + "\n";
    }
  }
  return s;
}

f64 raw_to_rad(const JointCalibration& j, f64 raw) { return (raw - j.zero_raw) * j.direction * kTau / 4096.0; }
f64 rad_to_raw(const JointCalibration& j, f64 rad) { return j.zero_raw + rad * j.direction * 4096.0 / kTau; }

}  // namespace kern::robot
