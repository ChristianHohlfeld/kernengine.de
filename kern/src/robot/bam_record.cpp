// BAM's identification drive on Kern's bus (kern/robot/robot.h, docs/roboter.md "Messfahrt"): Rhoban's
// bam/trajectory.py and bam/feetech/record.py, all_record.py (github.com/Rhoban/bam @ 62bd8ce12154340b).
#include <cmath>

#include "kern/robot/robot.h"

namespace kern::robot {

namespace {
constexpr f64 kTau = 6.283185307179586476925;
constexpr f64 kPi = 3.14159265358979323846;

/// bam/trajectory.py cubic_interpolate: keyframes (t, x, x'), the cubic through two of them, solved as BAM
/// solves it (the 4 x 4 system of the two points' value and slope; LU with partial pivoting, as numpy's).
f64 cubic_interpolate(Span<const std::array<f64, 3>> keys, f64 t) {
  if (t < keys[0][0]) return keys[0][1];
  if (t > keys[keys.size - 1][0]) return keys[keys.size - 1][1];
  for (std::size_t i = 0; i + 1 < keys.size; ++i) {
    if (!(keys[i][0] <= t && t <= keys[i + 1][0])) continue;
    const f64 t0 = keys[i][0], x0 = keys[i][1], x0p = keys[i][2], t1 = keys[i + 1][0], x1 = keys[i + 1][1], x1p = keys[i + 1][2];
    f64 a[4][5] = {{1, t0, t0 * t0, t0 * t0 * t0, x0},
                   {0, 1, 2 * t0, 3 * t0 * t0, x0p},
                   {1, t1, t1 * t1, t1 * t1 * t1, x1},
                   {0, 1, 2 * t1, 3 * t1 * t1, x1p}};
    for (int c = 0; c < 4; ++c) {
      int p = c;
      for (int r = c + 1; r < 4; ++r) if (std::fabs(a[r][c]) > std::fabs(a[p][c])) p = r;
      if (p != c) for (int k = 0; k < 5; ++k) std::swap(a[c][k], a[p][k]);
      for (int r = c + 1; r < 4; ++r) {
        const f64 f = a[r][c] / a[c][c];
        for (int k = c; k < 5; ++k) a[r][k] -= f * a[c][k];
      }
    }
    f64 w[4];
    for (int r = 3; r >= 0; --r) {
      f64 v = a[r][4];
      for (int k = r + 1; k < 4; ++k) v -= a[r][k] * w[k];
      w[r] = v / a[r][r];
    }
    return w[0] + w[1] * t + w[2] * t * t + w[3] * t * t * t;
  }
  return keys[keys.size - 1][1];
}

i32 to_raw(const BamRecording& r, f64 angle) {
  return static_cast<i32>(clamp(std::round(r.zero_raw + angle * 4096.0 / kTau), 0.0, 4095.0));
}
}  // namespace

const std::vector<std::string>& bam_trajectories() {
  static const std::vector<std::string> names = {"brutal", "lift_and_drop", "sin_time_square", "up_and_down", "sin_sin", "nothing"};
  return names;
}

bool bam_trajectory(std::string_view name, f64 t, f64& angle, bool& torque) {
  torque = true;
  if (name == "brutal") {   // a quarter turn at once, held, and back at once: the servo at its voltage's limit
    // BAM's Brutal (bam/trajectory.py from 0639780 "adding brutal trajectory, setting max pwm to 0.97 for
    // the sts3215" until it was taken out; all_record.py went on naming it): pi/2 between a quarter and
    // two thirds of the six seconds. The other four hardly reach the limit (duty at most 0.5; sin(t^2) in
    // 1 to 6 of 100 readings), so a fit of them alone leaves the stall torque open - docs/kalibrierung.md.
    angle = (t > 6.0 / 4 && t < 6.0 / 1.5) ? kPi / 2 : 0.0;
  } else if (name == "lift_and_drop") {   // a cubic to -pi/2 in 2 s, then the torque off: the arm drops
    static const std::array<f64, 3> keys[] = {{0.0, 0.0, 0.0}, {2.0, -kPi / 2, 0.0}};
    angle = cubic_interpolate(Span<const std::array<f64, 3>>(keys, 2), t);
    torque = t < 2.0;
  } else if (name == "sin_time_square") {   // ever faster: sin(t^2)
    angle = std::sin(t * t);
  } else if (name == "up_and_down") {   // slowly 0 -> pi/2 -> 0.8 pi/2
    static const std::array<f64, 3> keys[] = {{0.0, 0.0, 0.0}, {3.0, kPi / 2, 0.0}, {6.0, 0.8 * kPi / 2, 0.0}};
    angle = cubic_interpolate(Span<const std::array<f64, 3>>(keys, 3), t);
  } else if (name == "sin_sin") {   // many frequencies: sin(t) pi/2 + sin(5t) 0.5 sin(2t)
    angle = std::sin(t) * kPi / 2 + std::sin(5.0 * t) * 0.5 * std::sin(t * 2.0);
  } else if (name == "nothing") {   // the torque off all along: gravity alone
    angle = 0;
    torque = false;
  } else {
    return false;
  }
  return true;
}

json::Value bam_record(Bus& bus, const BamRecording& r, std::string* why) {
  auto fail = [&](std::string w) {
    if (why) *why = std::move(w);
    return json::Value();
  };
  f64 angle = 0;
  bool torque = false;
  if (!bam_trajectory(r.trajectory, 0, angle, torque)) return fail("unknown trajectory \"" + r.trajectory + "\"");
  if (!(r.mass > 0) || !(r.length > 0)) return fail("the mass (kg) and the arm's length (m) are needed");
  if (r.kp < 0 || r.kp > 255) return fail("P is a byte (0..255)");
  Transport& wire = bus.wire();
  // The speed register's unit (the HD-1910 / STS: bit 2 of the phase, as the runtime reads it).
  Reply ph = bus.read(r.id, kRegPhase, 1);
  if (!ph.ok()) return fail("servo " + std::to_string(r.id) + " does not answer");
  const f64 speed_unit = (ph.params[0] & 0x04) ? 1.0 : 50.0;
  // The servo as the walking controller has it (ServoOps::release_speed): no acceleration ramp, the
  // running speed at "no limit" (phase bit 3: 0 is fastest, else 3000 steps/s). BAM's record.py leaves
  // both as it finds them; the fit is of the servo as the robot runs it, so the drive sets them first -
  // what the firmware still does to a goal then is what the fit's max_velocity measures.
  bus.write_u8(r.id, kRegAcc, 0);
  bus.write_u16(r.id, kRegSpeed, static_cast<u16>((ph.params[0] & 0x08) ? 0 : static_cast<i32>(3000 / speed_unit)));
  // Position mode (record.py: set_mode 0). The mode is in the EEPROM: written only where it is another.
  Reply mode = bus.read(r.id, kRegMode, 1);
  if (mode.ok() && mode.params[0] != 0) {
    bus.unlock(r.id);
    bus.write_u8(r.id, kRegMode, 0);
    bus.lock(r.id);
  }
  auto goal = [&](f64 a) { bus.write_u16(r.id, kRegGoal, static_cast<u16>(to_raw(r, a))); };
  auto set_torque = [&](bool on) { bus.write_u8(r.id, kRegTorque, on ? 1 : 0); };
  // One second at the start pose: goal and torque as the trajectory says, P and D (record.py repeats it).
  const f64 begin = wire.now_ms();
  while (wire.now_ms() - begin < 1000.0) {
    if (torque) {
      goal(angle);
      set_torque(true);
    } else {
      set_torque(false);
    }
    bus.write_u8(r.id, kRegPRun, static_cast<u8>(r.kp));
    bus.write_u8(r.id, kRegDRun, 0);
    wire.sleep_ms(10);
  }
  json::Value log = json::Value::object();
  log.set("mass", r.mass);
  log.set("length", r.length);
  log.set("arm_mass", r.arm_mass);
  log.set("kp", r.kp);
  log.set("vin", r.vin);
  log.set("motor", r.motor);
  log.set("trajectory", r.trajectory);
  json::Value entries = json::Value::array();
  const f64 start = wire.now_ms();
  i32 misses = 0;
  for (;;) {
    const f64 t = (wire.now_ms() - start) / 1000.0;
    if (t >= kBamTrajectorySeconds) break;
    bool on = false;
    bam_trajectory(r.trajectory, t, angle, on);
    if (on != torque) {
      set_torque(on);
      torque = on;
      wire.sleep_ms(1);
    }
    if (torque) {
      goal(angle);
      wire.sleep_ms(1);
    }
    // Position, speed, load, voltage and temperature in one read (record.py asks three times).
    const f64 t0 = (wire.now_ms() - start) / 1000.0;
    Reply s = bus.read(r.id, kRegPresent, 8);
    const f64 t1 = (wire.now_ms() - start) / 1000.0;
    if (!s.ok() || s.params.size() < 8) {
      if (++misses > 20) {
        set_torque(false);
        return fail("servo " + std::to_string(r.id) + " stopped answering during the drive");
      }
      continue;
    }
    const u8* p = s.params.data();
    json::Value e = json::Value::object();
    e.set("position", (sign15(p[0] | p[1] << 8) - r.zero_raw) * kTau / 4096.0);
    e.set("speed", sign15(p[2] | p[3] << 8) * speed_unit * kTau / 4096.0);
    e.set("load", 0.0);   // (record.py writes 0: BAM does not use it)
    e.set("input_volts", p[6] * 0.1);
    e.set("temp", static_cast<f64>(p[7]));
    e.set("timestamp", (t0 + t1) / 2.0);
    e.set("goal_position", angle);
    e.set("torque_enable", torque);
    entries.push(std::move(e));
  }
  // Back to 0 at 1 rad/s from where it is, a second there, the torque off (record.py: the goals go out
  // whether or not the torque is on - after lift_and_drop the arm stays where it fell).
  f64 back = entries.size() ? entries[entries.size() - 1]["position"].as_number() : 0.0;
  while (back != 0) {
    back = back > 0 ? max_of(0.0, back - 0.01) : min_of(0.0, back + 0.01);
    goal(back);
    wire.sleep_ms(10);
  }
  goal(0);
  wire.sleep_ms(1000);
  set_torque(false);
  log.set("entries", std::move(entries));
  return log;
}

std::vector<json::Value> bam_record_all(Bus& bus, BamRecording r, std::string* why) {
  // all_record.py: P 4, 8, 16, 32; per P its trajectories in its order - "brutal" first, as it names
  // it (bam/trajectory.py at 62bd8ce no longer has it; here it is BAM's own, see bam_trajectory) -, a
  // 3 s pause after sin_time_square.
  std::vector<json::Value> logs;
  for (i32 kp : {4, 8, 16, 32}) {
    for (const char* t : {"brutal", "sin_sin", "lift_and_drop", "up_and_down", "sin_time_square"}) {
      r.kp = kp;
      r.trajectory = t;
      json::Value one = bam_record(bus, r, why);
      if (one.is_null()) return logs;
      logs.push_back(std::move(one));
      if (std::string_view(t) == "sin_time_square") bus.wire().sleep_ms(3000);
    }
  }
  return logs;
}

}  // namespace kern::robot
