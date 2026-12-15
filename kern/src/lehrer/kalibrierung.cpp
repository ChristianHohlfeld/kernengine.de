// Calibration of the digital twin (kalibrierung.h, docs/kalibrierung.md).
#include "kern/lehrer/kalibrierung.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "kern/core/json.h"
#include "kern/game/walker.h"
#include "kern/game/walker_policy.h"
#include "kern/lehrer/cmaes.h"
#include "kern/lehrer/ppo.h"
#include "kern/physics/physics.h"

namespace kern::lehrer {

namespace {

/// Splits CSV text into lines of numbers; comment lines ("# key value") go to `meta`. Lines that do
/// not start with a number (a header) are skipped.
bool read_csv(std::string_view text, std::vector<std::vector<f64>>& rows, std::vector<std::pair<std::string, f64>>* meta, std::string* error) {
  std::size_t at = 0;
  i32 line_no = 0;
  while (at < text.size()) {
    std::size_t end = text.find('\n', at);
    if (end == std::string_view::npos) end = text.size();
    std::string line(text.substr(at, end - at));
    at = end + 1;
    ++line_no;
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
    if (line.empty()) continue;
    if (line[0] == '#') {
      char key[64] = {};
      double value = 0;
      if (meta && std::sscanf(line.c_str(), "# %63s %lf", key, &value) == 2) meta->push_back({key, value});
      continue;
    }
    const char c0 = line[0];
    if (!(c0 == '-' || c0 == '+' || c0 == '.' || (c0 >= '0' && c0 <= '9'))) continue;  // the header
    std::vector<f64> row;
    const char* p = line.c_str();
    while (*p) {
      char* next = nullptr;
      const double v = std::strtod(p, &next);
      if (next == p || !std::isfinite(v)) {
        if (error) *error = "line " + std::to_string(line_no) + ": not a number";
        return false;
      }
      row.push_back(v);
      p = next;
      while (*p == ',' || *p == ' ' || *p == '\t' || *p == ';') ++p;
    }
    rows.push_back(std::move(row));
  }
  return true;
}

constexpr f32 kS = game::kWalkerScale;

/// Real seconds per physics step of the walker world (5 ms at 100 Hz and scale 4).
f32 step_seconds() { return 1.0f / (game::kWalkerStepHz * std::sqrt(kS)); }

}  // namespace

bool parse_servo_log(std::string_view csv, ServoLog& out, std::string* error) {
  std::vector<std::vector<f64>> rows;
  std::vector<std::pair<std::string, f64>> meta;
  if (!read_csv(csv, rows, &meta, error)) return false;
  ServoLog log;
  for (const auto& [k, v] : meta) {
    if (k == "mass") log.load.mass = static_cast<f32>(v);
    else if (k == "arm") log.load.arm = static_cast<f32>(v);
    else if (k == "inertia") log.load.inertia = static_cast<f32>(v);
    else if (k == "horizontal") log.load.horizontal_axis = v != 0;
  }
  for (const auto& r : rows) {
    if (r.size() < 3) {
      if (error) *error = "each line needs time, target, angle";
      return false;
    }
    if (!log.time.empty() && r[0] < log.time.back()) {
      if (error) *error = "time goes backwards";
      return false;
    }
    log.time.push_back(static_cast<f32>(r[0]));
    log.target.push_back(static_cast<f32>(r[1]));
    log.angle.push_back(static_cast<f32>(r[2]));
  }
  if (log.time.size() < 2 || log.load.mass <= 0 || log.load.inertia < 0) {
    if (error) *error = log.time.size() < 2 ? "too few samples" : "bad load";
    return false;
  }
  out = std::move(log);
  return true;
}

std::string servo_log_csv(const ServoLog& log) {
  std::string s;
  char buf[160];
  std::snprintf(buf, sizeof buf, "# mass %.9g\n# arm %.9g\n# inertia %.9g\n# horizontal %d\ntime,target,angle\n", log.load.mass, log.load.arm,
                log.load.inertia, log.load.horizontal_axis ? 1 : 0);
  s += buf;
  for (std::size_t i = 0; i < log.time.size(); ++i) {
    std::snprintf(buf, sizeof buf, "%.9g,%.9g,%.9g\n", log.time[i], log.target[i], log.angle[i]);
    s += buf;
  }
  return s;
}

namespace {

/// The rig: a fixed base and one link on a hinge about y, the load's mass at `arm` below the axis, at
/// the walker scale, with the walker's servo-joint softness (GameWorld builds servo joints so) and
/// the rotor (armature) on the joint, as on the duck. The link starts at angle `a0`.
physics::Joint build_rig(physics::World& w, const ServoLoad& load, f32 armature, f32 a0) {
  using namespace physics;
  const f32 s = kS, s3 = s * s * s, s5 = s3 * s * s;
  const f32 hz = game::kWalkerStepHz;
  const i32 substeps = game::kWalkerSubsteps;
  WorldSettings ws;
  ws.enable_sleep = false;
  ws.gravity = load.horizontal_axis ? Vec3{0, 0, -9.80665f} : Vec3{0, 0, 0};
  w.create(ws);
  BodySettings bs;
  bs.type = BodyType::fixed;
  const Body base = w.create_body(bs);
  const Vec3 axis{0, 1, 0};
  BodySettings ls;
  ls.rotation = Quat::axis_angle(axis, a0);
  ls.enable_sleep = false;
  const Body link = w.create_body(ls);
  ShapeSettings sh;  // a token shape (it touches nothing); the mass comes from the load
  sh.kind = ShapeKind::sphere;
  sh.radius = 0.005f * s;
  sh.center = Vec3{0, 0, -load.arm} * s;
  sh.material.mask_bits = 0;
  w.create_shape(link, sh);
  // The arm's inertia about its centre of mass; the rotor (armature) is on the joint, as on the duck.
  const f32 i0 = load.inertia;
  f32 inertia[6] = {i0, i0, i0, 0, 0, 0};
  for (f32& v : inertia) v *= s5;
  w.set_mass_data(link, load.mass * s3, Vec3{0, 0, -load.arm} * s, inertia);
  JointSettings j;
  j.body_a = base;
  j.body_b = link;
  j.frame_a = frame_from_axis({}, axis, false);
  j.frame_b = frame_from_axis({}, axis, false);
  j.constraint_hertz = min_of(240.0f, 0.5f * hz * static_cast<f32>(substeps));
  j.constraint_damping_ratio = 2;
  j.armature = armature * s5;
  return w.create_joint(j);
}

}  // namespace

std::vector<f32> simulate_servo(const game::ServoProfile& p, const ServoLog& log) {
  // The rig at the walker scale, with the walker's step rate, sub-steps and servo-joint softness
  // (GameWorld builds servo joints so), the servo law of the robot (game::servo_step).
  using namespace physics;
  const f32 s = kS, s4 = s * s * s * s, rs = std::sqrt(s);
  const f32 hz = game::kWalkerStepHz;
  const i32 substeps = game::kWalkerSubsteps;
  World w;
  const f32 a0 = log.angle.empty() ? 0.0f : log.angle[0];
  const Joint joint = build_rig(w, log.load, p.armature, a0);
  // As GameWorld feeds it: the command `delay` steps late, held between samples.
  const f32 dt = step_seconds();
  const i32 delay = max_of(0, static_cast<i32>(std::lround(p.delay / dt)));
  const f32 k = p.stiffness * s4, d = p.damping * s4 * rs, f = p.friction * s4, t = p.torque * s4;
  const game::ServoMotor* motor = game::servo_motor(p.motor);  // its motor model, else the spring law
  game::ServoMotorState motor_state;
  std::vector<f32> out(log.time.size(), a0);
  std::size_t k_out = 0, k_cmd = 0;
  while (k_out < log.time.size() && log.time[k_out] <= 0) ++k_out;
  const f32 t_end = log.time.back();
  for (i32 n = 0; static_cast<f32>(n) * dt <= t_end + dt; ++n) {
    const f32 sent = static_cast<f32>(n - delay) * dt;  // the command that arrives now was sent then
    while (k_cmd + 1 < log.time.size() && log.time[k_cmd + 1] <= sent + 1e-6f) ++k_cmd;
    const f32 target = sent < log.time[0] ? log.target[0] : log.target[k_cmd];
    if (motor) game::servo_motor_step(w, joint, target, *motor, motor_state, std::fabs(motor_state.asked), s, 1.0f / hz);
    else game::servo_step(w, joint, target, k, d, f, t);
    w.step(1.0f / hz, substeps);
    const f32 now = static_cast<f32>(n + 1) * dt;
    const f32 q = w.joint_angle(joint);
    while (k_out < log.time.size() && log.time[k_out] <= now + 1e-6f) out[k_out++] = q;
  }
  return out;
}

f32 servo_error(const game::ServoProfile& p, const ServoLog& log) {
  const std::vector<f32> sim = simulate_servo(p, log);
  f64 e = 0;
  for (std::size_t i = 0; i < sim.size(); ++i) e += static_cast<f64>(sim[i] - log.angle[i]) * (sim[i] - log.angle[i]);
  return sim.empty() ? 0.0f : static_cast<f32>(std::sqrt(e / static_cast<f64>(sim.size())));
}

// ---- an identification drive against the model ---------------------------------------------------

bool parse_bam_drive(std::string_view text, BamDrive& out, std::string* error) {
  auto fail = [&](const char* why) {
    if (error) *error = why;
    return false;
  };
  json::Value v;
  if (!json::parse(text, v, error)) return false;
  if (!v.is_object() || !v["entries"].is_array()) return fail("not a BAM log (no entries)");
  BamDrive d;
  auto number = [&](const char* key, f32& to, bool needed) {
    const json::Value* x = v.find(key);
    if (!x || !x->is_number() || !std::isfinite(x->as_number())) return !needed;
    to = static_cast<f32>(x->as_number());
    return true;
  };
  if (!number("mass", d.mass, true) || !number("length", d.length, true) || !number("kp", d.kp, true)) return fail("a BAM log names mass, length and kp");
  number("arm_mass", d.arm_mass, false);
  number("vin", d.vin, false);
  if (!(d.mass > 0) || !(d.length > 0) || d.arm_mass < 0 || !(d.kp > 0)) return fail("bad mass, length or kp");
  if (v["trajectory"].is_string()) d.trajectory = v["trajectory"].as_string();
  const f64 dt = v["dt"].as_number(0);   // (a processed log: a fixed raster, no timestamps)
  const json::Value& entries = v["entries"];
  for (std::size_t i = 0; i < entries.size(); ++i) {
    const json::Value& e = entries[i];
    const json::Value* position = e.find("position");
    const json::Value* goal = e.find("goal_position");
    const json::Value* stamp = e.find("timestamp");
    if (!position || !position->is_number() || !goal || !goal->is_number()) return fail("each entry needs position and goal_position");
    if (!(stamp && stamp->is_number()) && !(dt > 0)) return fail("each entry needs a timestamp (or the log a dt)");
    const f64 t = stamp && stamp->is_number() ? stamp->as_number() : static_cast<f64>(i) * dt;
    if (!std::isfinite(t) || !std::isfinite(position->as_number()) || !std::isfinite(goal->as_number())) return fail("not a number");
    if (!d.time.empty() && static_cast<f32>(t) < d.time.back()) return fail("time goes backwards");
    const json::Value* on = e.find("torque_enable");
    d.time.push_back(static_cast<f32>(t));
    d.position.push_back(static_cast<f32>(position->as_number()));
    d.goal.push_back(static_cast<f32>(goal->as_number()));
    d.torque.push_back(!on || on->truthy() ? 1 : 0);
    d.volts.push_back(static_cast<f32>(e["input_volts"].as_number(0)));
  }
  if (d.time.size() < 2) return fail("too few entries");
  out = std::move(d);
  return true;
}

f32 bam_drive_voltage(const BamDrive& d) {
  std::vector<f32> measured;
  for (f32 x : d.volts)
    if (x > 4.0f) measured.push_back(x);
  if (measured.empty() || measured.size() * 2 < d.volts.size()) return d.vin;
  std::sort(measured.begin(), measured.end());
  return measured[measured.size() / 2];
}

ServoLoad bam_drive_load(const BamDrive& d) {
  // bam/testbench.py Pendulum: about the axis m l^2 + m_arm l^2 / 3; gravity (m + m_arm / 2) g l sin q.
  ServoLoad load;
  const f64 mass = static_cast<f64>(d.mass) + d.arm_mass, l = d.length;
  const f64 centre = (d.mass * l + d.arm_mass * l / 2) / mass;
  const f64 about_axis = d.mass * l * l + d.arm_mass * l * l / 3;
  load.mass = static_cast<f32>(mass);
  load.arm = static_cast<f32>(centre);
  load.inertia = static_cast<f32>(max_of(0.0, about_axis - mass * centre * centre));
  load.horizontal_axis = true;
  return load;
}

std::vector<f32> simulate_bam_drive(const game::ServoProfile& p, const BamDrive& d, f32 offset) {
  const game::ServoMotor* motor = game::servo_motor(p.motor);
  if (!motor || d.time.empty()) return {};
  using namespace physics;
  const f32 hz = game::kWalkerStepHz;
  const i32 substeps = game::kWalkerSubsteps;
  // The rig's angle is the arm's against the plumb line; the servo reads it less `offset`.
  const f32 a0 = d.position[0] + offset;
  World w;
  const Joint joint = build_rig(w, bam_drive_load(d), p.armature, a0);
  game::ServoMotorState st;
  st.gain = d.kp;                       // the firmware's P of this drive
  st.voltage = bam_drive_voltage(d);    // the bench's supply, as the servo measured it: no sag on top
  st.voltage_drop = 0;
  st.friction_scale = p.friction_scale;
  const f64 dt = step_seconds(), t0 = d.time[0], t_end = d.time.back();
  const std::size_t count = d.time.size();
  std::vector<f32> out(count, d.position[0]);
  std::size_t k_cmd = 0, k_out = 0;
  while (k_out < count && d.time[k_out] <= t0) ++k_out;
  f32 before = a0;
  for (i32 n = 0; k_out < count && t0 + n * dt <= t_end; ++n) {
    // The command that stands at this step's begin, held over the step.
    const f64 now = t0 + n * dt;
    while (k_cmd + 1 < count && d.time[k_cmd + 1] <= now + 1e-6) ++k_cmd;
    st.off = d.torque[k_cmd] == 0;
    game::servo_motor_step(w, joint, d.goal[k_cmd] + offset, *motor, st, 0.0f, kS, 1.0f / hz);
    w.step(1.0f / hz, substeps);
    const f32 q = w.joint_angle(joint);
    // The readings within this step: between the angles at its two ends.
    while (k_out < count && d.time[k_out] <= now + dt + 1e-6) {
      const f32 part = clamp(static_cast<f32>((d.time[k_out] - now) / dt), 0.0f, 1.0f);
      out[k_out++] = before + part * (q - before) - offset;
    }
    before = q;
  }
  while (k_out < count) out[k_out++] = before - offset;
  return out;
}

namespace {

BamDriveError bam_drive_error(const game::ServoProfile& p, const BamDrive& d, f32 offset) {
  BamDriveError e;
  e.name = d.name;
  e.trajectory = d.trajectory;
  e.kp = d.kp;
  e.volts = bam_drive_voltage(d);
  const std::vector<f32> sim = simulate_bam_drive(p, d, offset);
  e.readings = static_cast<i32>(sim.size());
  f64 sum = 0, squares = 0;
  for (std::size_t i = 0; i < sim.size(); ++i) {
    const f64 x = std::fabs(static_cast<f64>(sim[i]) - d.position[i]);
    sum += x;
    squares += x * x;
    e.worst = max_of(e.worst, static_cast<f32>(x));
  }
  if (!sim.empty()) {
    e.mean = static_cast<f32>(sum / static_cast<f64>(sim.size()));
    e.rms = static_cast<f32>(std::sqrt(squares / static_cast<f64>(sim.size())));
  }
  return e;
}

/// The mean absolute difference over all readings of all drives (each drive a simulation of its own:
/// `run` spreads them over the threads there are).
f32 bam_mean(const game::ServoProfile& p, const std::vector<BamDrive>& drives, f32 offset, const ParallelFor& run, std::vector<BamDriveError>* each = nullptr) {
  std::vector<BamDriveError> errors(drives.size());
  run(static_cast<i32>(drives.size()), [&](i32 i) { errors[static_cast<std::size_t>(i)] = bam_drive_error(p, drives[static_cast<std::size_t>(i)], offset); });
  f64 sum = 0;
  i64 n = 0;
  for (const BamDriveError& e : errors) {
    sum += static_cast<f64>(e.mean) * e.readings;
    n += e.readings;
  }
  if (each) *each = std::move(errors);
  return n ? static_cast<f32>(sum / static_cast<f64>(n)) : 0.0f;
}

}  // namespace

bool judge_bam_drives(const game::ServoProfile& p, const std::vector<BamDrive>& drives, BamJudgement& out, std::string* error) {
  if (!game::servo_motor(p.motor)) {
    if (error) *error = "the profile " + p.name + " has no motor model to hold a drive against";
    return false;
  }
  if (drives.empty()) {
    if (error) *error = "no drives";
    return false;
  }
  BamJudgement j;
  const ParallelFor run = thread_pool();
  j.mean_without_offset = bam_mean(p, drives, 0, run);
  // One number for the bench: where the arm hangs against the servo's zero. A golden-section search
  // (gravity pulls every drive toward the same line: the distance has one valley).
  const f64 golden = 0.6180339887498949;
  f64 lo = -0.15, hi = 0.15;
  f64 a = hi - golden * (hi - lo), b = lo + golden * (hi - lo);
  f32 fa = bam_mean(p, drives, static_cast<f32>(a), run), fb = bam_mean(p, drives, static_cast<f32>(b), run);
  for (i32 k = 0; k < 14; ++k) {   // (to a third of a milliradian)
    if (fa < fb) {
      hi = b; b = a; fb = fa;
      a = hi - golden * (hi - lo);
      fa = bam_mean(p, drives, static_cast<f32>(a), run);
    } else {
      lo = a; a = b; fa = fb;
      b = lo + golden * (hi - lo);
      fb = bam_mean(p, drives, static_cast<f32>(b), run);
    }
  }
  j.offset = static_cast<f32>(fa < fb ? a : b);
  if (min_of(fa, fb) >= j.mean_without_offset) j.offset = 0;   // (nothing gained: the bench's zero is the plumb line)
  j.mean = bam_mean(p, drives, j.offset, run, &j.drives);
  j.verdict = j.mean <= kBamFits ? BamVerdict::fits : j.mean <= kBamBorderline ? BamVerdict::borderline : BamVerdict::differs;
  out = std::move(j);
  return true;
}

std::string bam_judgement_text(const BamJudgement& j, const game::ServoProfile& p) {
  std::string s;
  char line[512];
  const game::ServoMotor* motor = game::servo_motor(p.motor);
  std::snprintf(line, sizeof line, "drives against the servo model %s (%s): simulated - measured angle, mrad\n", p.name.c_str(), p.motor.c_str());
  s += line;
  std::snprintf(line, sizeof line, "  %-28s %-16s %4s %5s %8s %8s %8s %8s\n", "drive", "trajectory", "P", "V", "readings", "mean", "rms", "worst");
  s += line;
  bool low = false;
  for (const BamDriveError& e : j.drives) {
    std::snprintf(line, sizeof line, "  %-28s %-16s %4.0f %5.1f %8d %8.1f %8.1f %8.1f\n", e.name.c_str(), e.trajectory.c_str(), static_cast<double>(e.kp),
                  static_cast<double>(e.volts), e.readings, static_cast<double>(e.mean) * 1000, static_cast<double>(e.rms) * 1000,
                  static_cast<double>(e.worst) * 1000);
    s += line;
    if (motor && e.volts < motor->vin_min) low = true;
  }
  if (low) {
    std::snprintf(line, sizeof line, "  (a drive below %.1f V is replayed at %.1f V, the model's lowest battery: drive on the robot's battery, 7.4 V)\n",
                  static_cast<double>(motor->vin_min), static_cast<double>(motor->vin_min));
    s += line;
  }
  std::snprintf(line, sizeof line, "offset %+.1f mrad: where the arm hangs against the servo's zero (--null); without it the mean is %.1f mrad\n",
                static_cast<double>(j.offset) * 1000, static_cast<double>(j.mean_without_offset) * 1000);
  s += line;
  if (std::fabs(j.offset) > 0.149f) s += "  (the offset is at the end of what is searched, 150 mrad: the arm does not hang near the servo's zero, or this is another servo)\n";
  std::snprintf(line, sizeof line, "all drives: mean %.1f mrad\n", static_cast<double>(j.mean) * 1000);
  s += line;
  const double fits = static_cast<double>(kBamFits) * 1000, borderline = static_cast<double>(kBamBorderline) * 1000;
  if (j.verdict == BamVerdict::fits)
    std::snprintf(line, sizeof line, "verdict: FITS (up to %.0f mrad) - this servo is the one the model describes; a network trained on the model is for this servo\n", fits);
  else if (j.verdict == BamVerdict::borderline)
    std::snprintf(line, sizeof line, "verdict: BORDERLINE (%.0f to %.0f mrad) - close to the model, not the same: check mass, length and battery as given, "
                                     "see which drives are far, and consider a fit of this servo (bam.fit) before walking\n", fits, borderline);
  else
    std::snprintf(line, sizeof line, "verdict: DIFFERS (over %.0f mrad) - not the servo the model describes: fit it from these logs "
                                     "(bam.fit --actuator sts3215 --model m6) and train on that fit before the robot walks\n", borderline);
  s += line;
  return s;
}

namespace {

f32 rms_over(const game::ServoProfile& p, const std::vector<ServoLog>& logs) {
  f64 e = 0;
  std::size_t n = 0;
  for (const ServoLog& l : logs) {
    const f32 r = servo_error(p, l);
    e += static_cast<f64>(r) * r * static_cast<f64>(l.time.size());
    n += l.time.size();
  }
  return n ? static_cast<f32>(std::sqrt(e / static_cast<f64>(n))) : 0.0f;
}

/// The fitted parameters, x = 0 at `start`: the five gains as logarithms of their ratio to the start
/// (a factor e per unit), the delay in 10 ms units.
game::ServoProfile from_x(const game::ServoProfile& start, const std::vector<f64>& x) {
  game::ServoProfile p = start;
  auto g = [&](f32 v, f64 xi) { return static_cast<f32>(v * kern::dm::exp(clamp(xi, -4.0, 4.0))); };
  p.stiffness = g(start.stiffness, x[0]);
  p.damping = g(max_of(start.damping, 1e-6f), x[1]);
  p.friction = g(max_of(start.friction, 1e-6f), x[2]);
  p.torque = g(start.torque, x[3]);
  p.armature = g(max_of(start.armature, 1e-7f), x[4]);
  p.delay = static_cast<f32>(clamp(start.delay + 0.01 * x[5], 0.0, 0.2));
  return p;
}

}  // namespace

CalibrationReport calibrate_servo(const game::ServoProfile& start, const std::vector<ServoLog>& fit, const std::vector<ServoLog>& holdout,
                                  i32 generations, u64 seed, i32 threads) {
  CalibrationReport rep;
  rep.fit_rms_before = rms_over(start, fit);
  rep.holdout_rms_before = rms_over(start, holdout);
  const ParallelFor run = thread_pool(max_of(1, threads));
  const CmaesResult r = cmaes_minimise(
      std::vector<f64>(6, 0.0), 0.5, generations, seed,
      [&](const std::vector<std::vector<f64>>& xs, std::vector<f64>& costs) {
        run(static_cast<i32>(xs.size()), [&](i32 i) {
          costs[static_cast<std::size_t>(i)] = rms_over(from_x(start, xs[static_cast<std::size_t>(i)]), fit);
        });
      },
      12);
  rep.profile = from_x(start, r.best);
  rep.profile.source = "calibrated on " + std::to_string(fit.size()) + " bench log(s) from " + start.name;
  rep.fit_rms = rms_over(rep.profile, fit);
  rep.holdout_rms = rms_over(rep.profile, holdout);
  rep.evaluations = r.evaluations;
  return rep;
}

// ---- the whole robot ----------------------------------------------------------------------------

bool parse_robot_log(std::string_view csv, RobotLog& out, std::string* error) {
  std::vector<std::vector<f64>> rows;
  if (!read_csv(csv, rows, nullptr, error)) return false;
  RobotLog log;
  for (const auto& r : rows) {
    if (r.size() != static_cast<std::size_t>(kObs + kActions)) {
      if (error) *error = "each line needs 61 observations and 14 actions";
      return false;
    }
    log.observation.emplace_back(r.begin(), r.begin() + kObs);
    log.action.emplace_back(r.begin() + kObs, r.end());
  }
  if (log.action.empty()) {
    if (error) *error = "empty log";
    return false;
  }
  out = std::move(log);
  return true;
}

std::string robot_log_csv(const RobotLog& log) {
  std::string s;
  for (i32 i = 0; i < kObs; ++i) s += "obs" + std::to_string(i) + ",";
  for (i32 i = 0; i < kActions; ++i) s += "act" + std::to_string(i) + (i + 1 < kActions ? "," : "\n");
  char buf[32];
  for (std::size_t t = 0; t < log.action.size(); ++t) {
    for (f32 v : log.observation[t]) { std::snprintf(buf, sizeof buf, "%.9g,", v); s += buf; }
    for (std::size_t i = 0; i < log.action[t].size(); ++i) {
      std::snprintf(buf, sizeof buf, "%.9g%s", log.action[t][i], i + 1 < log.action[t].size() ? "," : "\n");
      s += buf;
    }
  }
  return s;
}

LogDelta compare_robot_log(const RobotLog& log, const game::ServoProfile& servo) {
  DuckEnv env(make_stand_task(), 1, game::kWalkerSubsteps);
  env.task().randomize = false;
  env.servo = servo;
  env.reset();
  LogDelta d;
  f64 g = 0, gr = 0, q = 0, v = 0, qj[kActions] = {};
  for (std::size_t t = 0; t < log.action.size(); ++t) {
    const f32* o = env.observation();  // what the simulated robot sees before tick t
    const std::vector<f32>& r = log.observation[t];
    for (i32 i = 0; i < 3; ++i) g += static_cast<f64>(o[i] - r[i]) * (o[i] - r[i]);
    for (i32 i = 3; i < 6; ++i) gr += static_cast<f64>(o[i] - r[i]) * (o[i] - r[i]);
    for (i32 j = 0; j < kActions; ++j) {
      const f64 e = o[6 + j] - r[static_cast<std::size_t>(6 + j)];
      q += e * e;
      qj[j] += e * e;
      v += static_cast<f64>(o[20 + j] - r[static_cast<std::size_t>(20 + j)]) * (o[20 + j] - r[static_cast<std::size_t>(20 + j)]);
    }
    env.step(log.action[t].data());
    ++d.ticks;
  }
  const f64 n = max_of(1, d.ticks);
  d.gyro = static_cast<f32>(std::sqrt(g / (3 * n)));
  d.gravity = static_cast<f32>(std::sqrt(gr / (3 * n)));
  d.joint_pos = static_cast<f32>(std::sqrt(q / (kActions * n)));
  d.joint_vel = static_cast<f32>(std::sqrt(v / (kActions * n)));
  for (i32 j = 0; j < kActions; ++j) d.joint_pos_each[j] = static_cast<f32>(std::sqrt(qj[j] / n));
  return d;
}

RobotLog simulated_robot_log(const game::ServoProfile& servo, i32 ticks) {
  auto policy = game::walker_policy("velstand.onnx");
  DuckEnv env(make_stand_task(), 1, game::kWalkerSubsteps);
  env.task().randomize = false;
  env.servo = servo;
  env.reset();
  RobotLog log;
  for (i32 t = 0; t < ticks; ++t) {
    std::vector<f32> o(env.observation(), env.observation() + kObs);
    o[48] = t < 50 ? 0.0f : 0.15f;  // stand, walk forward, turn
    o[50] = t < 150 ? 0.0f : 0.6f;
    std::vector<f32> a(kActions, 0.0f);
    if (policy) policy->run(o.data(), a.data());
    log.observation.push_back(o);
    log.action.push_back(a);
    env.step(a.data());
  }
  return log;
}

}  // namespace kern::lehrer
