// The calibration file of the replica's runtime (/etc/robot/feetech-ft5/hd1910-calibration.toml),
// read and written as the replica's Studio writes it (software/studio/studio/commit.py
// render_calibration), and the conversion between a register reading and the model's radians.
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstring>

#include "kern/robot/robot.h"

namespace kern::robot {

const char* const kJointNames[kJoints] = {
    "left_hip_yaw", "left_hip_roll", "left_hip_pitch", "left_knee", "left_ankle",
    "neck_pitch", "head_pitch", "head_yaw", "head_roll", "mouth",
    "right_hip_yaw", "right_hip_roll", "right_hip_pitch", "right_knee", "right_ankle",
};

namespace {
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

std::string_view trim(std::string_view s) {
  while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r')) s.remove_prefix(1);
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
  return s;
}
bool number(std::string_view s, f64& out) {
  std::string t(trim(s));
  if (t.empty()) return false;
  char* end = nullptr;
  out = std::strtod(t.c_str(), &end);
  return end && *end == 0 && std::isfinite(out);
}
bool boolean(std::string_view s, bool& out) {
  s = trim(s);
  if (s == "true") { out = true; return true; }
  if (s == "false") { out = false; return true; }
  return false;
}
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
  Calibration c;
  c.joints.clear();
  auto fail = [&](i32 line, const std::string& why) { if (error) *error = "line " + std::to_string(line) + ": " + why; return false; };
  enum { top, joint, other } section = top;
  i32 line_no = 0;
  std::size_t at = 0;
  while (at <= text.size()) {
    std::size_t nl = text.find('\n', at);
    if (nl == std::string_view::npos) nl = text.size();
    std::string_view line = text.substr(at, nl - at);
    at = nl + 1;
    ++line_no;
    // comments (no '#' inside the values this file holds)
    if (std::size_t h = line.find('#'); h != std::string_view::npos && line.find('"') > h) line = line.substr(0, h);
    line = trim(line);
    if (line.empty()) { if (nl == text.size()) break; continue; }
    if (line == "[[joints]]") { section = joint; c.joints.emplace_back(); continue; }
    if (line.front() == '[') { section = other; continue; }   // [imu_mounts.*]: kept by the replica, not by us
    const std::size_t eq = line.find('=');
    if (eq == std::string_view::npos) return fail(line_no, "expected key = value");
    const std::string_view key = trim(line.substr(0, eq)), val = trim(line.substr(eq + 1));
    if (section == other) continue;
    if (section == top) {
      if (key == "motion_enabled") { if (!boolean(val, c.motion_enabled)) return fail(line_no, "motion_enabled: true or false"); }
      else if (key == "imu_mount_verified") { if (!boolean(val, c.imu_mount_verified)) return fail(line_no, "imu_mount_verified: true or false"); }
      else if (key == "units_verified") { if (!boolean(val, c.units_verified)) return fail(line_no, "units_verified: true or false"); }
      else if (key == "current_ma_per_count") { if (!number(val, c.current_ma_per_count)) return fail(line_no, "current_ma_per_count: a number"); }
      else if (key == "imu_mount_quat") {
        if (val.size() < 2 || val.front() != '[' || val.back() != ']') return fail(line_no, "imu_mount_quat: [w, x, y, z]");
        std::string_view in = val.substr(1, val.size() - 2);
        for (i32 k = 0; k < 4; ++k) {
          const std::size_t comma = in.find(',');
          if ((k < 3) != (comma != std::string_view::npos) || !number(in.substr(0, comma), c.imu_mount_quat[k])) return fail(line_no, "imu_mount_quat: four numbers");
          if (comma != std::string_view::npos) in = in.substr(comma + 1);
        }
      }
      continue;   // other keys (imu_bus_protocol ...) belong to the replica's runtime
    }
    JointCalibration& j = c.joints.back();
    f64 n = 0;
    if (key == "name") {
      if (val.size() < 2 || val.front() != '"' || val.back() != '"') return fail(line_no, "name: a string");
      j.name = std::string(val.substr(1, val.size() - 2));
    } else if (key == "id") {
      if (!number(val, n) || n != std::floor(n) || n < 0 || n >= 254 || n == kImuId) return fail(line_no, "id: an integer below 254, not 200");
      j.id = static_cast<u8>(n);
    } else if (key == "zero_raw") {
      if (!number(val, n) || n != std::floor(n) || n < 0 || n > 4095) return fail(line_no, "zero_raw: 0-4095");
      j.zero_raw = static_cast<i32>(n);
    } else if (key == "direction") {
      if (!number(val, n) || (n != 1 && n != -1)) return fail(line_no, "direction: 1 or -1");
      j.direction = static_cast<i32>(n);
    } else if (key == "calibrated") {
      if (!boolean(val, j.calibrated)) return fail(line_no, "calibrated: true or false");
    } else if (key == "min_rad") {
      if (!number(val, j.min_rad)) return fail(line_no, "min_rad: a number");
      j.has_limits = true;
    } else if (key == "max_rad") {
      if (!number(val, j.max_rad)) return fail(line_no, "max_rad: a number");
      j.has_limits = true;
    }
    if (nl == text.size()) break;
  }
  if (static_cast<i32>(c.joints.size()) != kJoints) { if (error) *error = "the file has " + std::to_string(c.joints.size()) + " joints, 15 expected"; return false; }
  for (i32 i = 0; i < kJoints; ++i)
    if (c.joints[i].name != kJointNames[i]) { if (error) *error = "joint " + std::to_string(i + 1) + " must be " + kJointNames[i]; return false; }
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
