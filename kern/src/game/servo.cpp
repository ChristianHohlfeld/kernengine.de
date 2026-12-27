// Device models (servo.h): profiles as JSON and the position servo's law.
#include "kern/game/servo.h"

#include <cmath>
#include <deque>
#if !defined(__wasi__)
#include <mutex>
#endif

#include "kern/core/dmath.h"
#include "kern/core/json.h"

namespace kern::game {

namespace {

// `quiet`: written only when it differs from a profile's default (the fields that came later), so that
// a profile without them is the same file as before.
struct Field { const char* key; f32 ServoProfile::*member; f32 lo, hi; bool quiet = false; };
constexpr Field kFields[] = {
    {"stiffness", &ServoProfile::stiffness, 0, 1e6f},          {"damping", &ServoProfile::damping, 0, 1e6f},
    {"friction", &ServoProfile::friction, 0, 1e6f},            {"torque", &ServoProfile::torque, 0, 1e6f},
    {"armature", &ServoProfile::armature, 0, 1e3f},            {"delay", &ServoProfile::delay, 0, 1},
    {"spreadStiffness", &ServoProfile::spread_stiffness, 0, 1}, {"spreadDamping", &ServoProfile::spread_damping, 0, 1},
    {"spreadFriction", &ServoProfile::spread_friction, 0, 1},   {"spreadTorque", &ServoProfile::spread_torque, 0, 1},
    {"spreadArmature", &ServoProfile::spread_armature, 0, 1},   {"delayMin", &ServoProfile::delay_min, 0, 1},
    {"delayMax", &ServoProfile::delay_max, 0, 1},
    {"voltage", &ServoProfile::voltage, 0, 100},                {"voltageDrop", &ServoProfile::voltage_drop, -1, 100},
    {"frictionScale", &ServoProfile::friction_scale, 0, 100},   {"voltageMin", &ServoProfile::voltage_min, 0, 100},
    {"voltageMax", &ServoProfile::voltage_max, 0, 100},         {"voltageDropMin", &ServoProfile::voltage_drop_min, 0, 100},
    {"voltageDropMax", &ServoProfile::voltage_drop_max, -1, 100},
    {"frictionScaleMin", &ServoProfile::friction_scale_min, 0, 100, true}, {"frictionScaleMax", &ServoProfile::friction_scale_max, -1, 100, true},
    {"play", &ServoProfile::play, 0, 0.5f, true},
    {"robotMass", &ServoProfile::robot_mass, 0, 100, true},
    {"robotMassMin", &ServoProfile::robot_mass_min, 0, 100, true}, {"robotMassMax", &ServoProfile::robot_mass_max, -1, 100, true},
    {"robotToes", &ServoProfile::robot_toes, 0, 100, true}, {"robotHead", &ServoProfile::robot_head, 0, 100, true},
    {"robotHeadForward", &ServoProfile::robot_head_forward, -0.1f, 0.1f, true}, {"robotHeadUp", &ServoProfile::robot_head_up, -0.1f, 0.1f, true},
    {"robotHeadSpread", &ServoProfile::robot_head_spread, 0, 1, true}, {"robotHeadPlace", &ServoProfile::robot_head_place, 0, 0.05f, true},
    {"sensorDelayMax", &ServoProfile::sensor_delay_max, 0, 0.1f, true}, {"sensorFilter", &ServoProfile::sensor_filter, 0, 1, true},
};

}  // namespace

namespace {
// Motor models registered from fits (register_servo_fit). Entries are never removed or changed: a
// pointer to one stays good for the process.
struct FitEntry {
  std::string name, source, device, json;
  ServoMotor motor{};
  f32 armature = 0, command_delay = 0;
};
// The Lehrer builds worlds on several threads at once: one at a time in the registry. (WebAssembly
// runs on one thread, as in builtin_meshes.cpp.)
#if !defined(__wasi__)
std::mutex& fits_mutex() { static std::mutex m; return m; }
#define KERN_FITS_LOCK() const std::lock_guard<std::mutex> lock(fits_mutex())
#else
#define KERN_FITS_LOCK() do {} while (false)
#endif
std::deque<FitEntry>& fits() { static std::deque<FitEntry> f; return f; }
const FitEntry* find_fit(std::string_view name) {
  KERN_FITS_LOCK();
  for (const FitEntry& e : fits()) if (e.name == name) return &e;
  return nullptr;
}
const ServoMotor* builtin_motor(std::string_view name);

}  // namespace

std::string servo_fit_json(std::string_view motor) {
  const FitEntry* e = find_fit(motor);
  return e ? e->json : std::string();
}

bool register_servo_fit(std::string_view name, std::string_view source, std::string_view device, std::string_view bam_json, ServoFit& out, std::string* error) {
  auto fail = [&](const std::string& why) { if (error) *error = why; return false; };
  bool plain = !name.empty() && name.size() <= 40;
  for (char c : name) plain = plain && ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-');
  if (!plain) return fail("a fit's motor name is 1 to 40 lower-case letters, digits and '-'");
  if (builtin_motor(name)) return fail("the motor model " + std::string(name) + " is built in");
  json::Value v;
  std::string parse_error;
  if (!json::parse(bam_json, v, &parse_error) || !v.is_object()) return fail("not a BAM fit: " + (parse_error.empty() ? std::string("no object") : parse_error));
  auto text = [&](const char* key) { const json::Value* x = v.find(key); return x && x->is_string() ? x->as_string() : std::string(); };
  if (text("model") != "m6" || text("actuator") != "sts3215")
    return fail("a fit of model \"m6\" on actuator \"sts3215\" is read (bam.fit --actuator sts3215 --model m6), this is model \"" + text("model") + "\" on \"" + text("actuator") + "\"");
  // BAM's keys, in the order the motor model holds them.
  static const char* const keys[] = {"kt", "R", "error_gain_ratio", "armature", "command_delay", "friction_base", "friction_stribeck", "load_friction_motor",
                                     "load_friction_external", "load_friction_motor_stribeck", "load_friction_external_stribeck", "load_friction_motor_quad",
                                     "load_friction_external_quad", "dtheta_stribeck", "alpha", "friction_viscous", "max_velocity"};
  f32 n[std::size(keys)];
  json::Value kept = json::Value::object();
  for (std::size_t i = 0; i < std::size(keys); ++i) {
    const json::Value* x = v.find(keys[i]);
    if (!x && std::string_view(keys[i]) == "command_delay") {
      // Rhoban BAM's own fit does not identify a command delay (the HD-1910 files Kern has built in
      // carry one, from the bench they were measured on). Without one the servo answers as late as the
      // built-in hd1910 does on its bench, 6 ms: the same servo on the same bus. Training draws the
      // delay from the profile's range either way.
      n[i] = 0.006005265953265889f;
      continue;
    }
    if (!x || !x->is_number() || !std::isfinite(x->as_number()) || x->as_number() < 0) return fail(std::string("the fit has no number \"") + keys[i] + "\" (0 or more)");
    n[i] = static_cast<f32>(x->as_number());
    kept.set(keys[i], x->as_number());
  }
  if (!(n[0] > 0) || !(n[1] > 0) || !(n[2] > 0)) return fail("the fit's kt, R and error_gain_ratio must be more than 0");
  kept.set("model", std::string("m6"));
  kept.set("actuator", std::string("sts3215"));
  const std::string canonical = json::stringify(kept);
  KERN_FITS_LOCK();
  for (const FitEntry& e : fits())
    if (e.name == name) {
      if (e.json != canonical || e.device != device) return fail("another fit is registered as " + std::string(name) + " already");
      out = {&e.motor, e.armature, e.command_delay};
      return true;
    }
  FitEntry& e = fits().emplace_back();
  e.name = std::string(name);
  e.source = std::string(source);
  e.device = std::string(device);
  e.json = canonical;
  e.armature = n[3];
  e.command_delay = n[4];
  // As the built-in hd1910-m6 (servo_motor): the fit's numbers, the firmware gain and battery the robot
  // runs the servo at (P 5, 7.4 V, no sag of its own), the STS3215's constants (duty 0.166 per rad and
  // P times the fitted error_gain_ratio, PWM limit 0.97), the Micro Duck's battery floor (6 V), BAM's
  // stiff friction row, the goal slew at the fit's max_velocity.
  e.motor = ServoMotor{e.name.c_str(), e.source.c_str(), e.device.c_str(),
                       n[0], n[1],
                       5.0f, 0.166f * n[2], 0.97f,
                       7.4f, 6.0f, 0.0f,
                       n[5], n[6],
                       n[7], n[8],
                       n[9], n[10],
                       n[11], n[12],
                       n[13], n[14],
                       n[15],
                       200.0f / 0.9999f, 0.99f,
                       n[16]};
  out = {&e.motor, e.armature, e.command_delay};
  return true;
}

std::string to_json(const ServoProfile& p) {
  json::Value o = json::Value::object();
  o.set("kind", std::string("servo"));
  o.set("name", p.name);
  if (!p.source.empty()) o.set("source", p.source);
  if (!p.motor.empty()) o.set("motor", p.motor);
  // (a motor model of one's own fit: the file is the whole servo, the fit with it)
  if (const std::string fit = servo_fit_json(p.motor); !fit.empty()) {
    json::Value f;
    if (json::parse(fit, f)) {
      if (const FitEntry* e = find_fit(p.motor)) o.set("device", e->device);
      o.set("fit", f);
    }
  }
  const ServoProfile defaults;
  for (const Field& f : kFields)
    if (!f.quiet || p.*(f.member) != defaults.*(f.member)) o.set(f.key, static_cast<f64>(p.*(f.member)));
  return json::stringify(o, 2) + "\n";
}

bool servo_profile_from_json(std::string_view text, ServoProfile& out, std::string* error) {
  json::Value v;
  if (!json::parse(text, v, error)) return false;
  if (!v.is_object() || (v.has("kind") && v["kind"].as_string() != "servo")) {
    if (error) *error = "not a servo profile";
    return false;
  }
  ServoProfile p;
  if (const json::Value* n = v.find("name"); n && n->is_string()) p.name = n->as_string();
  if (const json::Value* s = v.find("source"); s && s->is_string()) p.source = s->as_string();
  if (const json::Value* m = v.find("motor"); m && m->is_string()) {
    p.motor = m->as_string();
    if (const json::Value* fit = v.find("fit"); fit && fit->is_object() && !p.motor.empty()) {
      // The servo's own fit rides in the file: its motor model is registered from it.
      const json::Value* device = v.find("device");
      ServoFit registered;
      if (!register_servo_fit(p.motor, p.source, device && device->is_string() ? device->as_string() : std::string("hd1910"), json::stringify(*fit), registered, error)) return false;
    }
    if (!p.motor.empty() && !servo_motor(p.motor)) {
      if (error) *error = "no motor model " + p.motor;
      return false;
    }
  }
  for (const Field& f : kFields) {
    const json::Value* x = v.find(f.key);
    if (!x) continue;
    const f64 d = x->as_number(-1);
    if (!x->is_number() || !(d >= f.lo && d <= f.hi)) {
      if (error) *error = std::string("bad value for ") + f.key;
      return false;
    }
    p.*(f.member) = static_cast<f32>(d);
  }
  if (p.stiffness <= 0 || p.torque <= 0) {
    if (error) *error = "stiffness and torque must be positive";
    return false;
  }
  if (p.delay_max < p.delay_min) p.delay_max = p.delay_min;
  out = std::move(p);
  return true;
}

void servo_step(physics::World& world, const physics::Joint& joint, f32 target, f32 stiffness, f32 damping, f32 friction, f32 torque) {
  // A position servo from Box3D's own joint parts (docs/physics.md section 5):
  // * torque K x (target - angle) - D x speed: the revolute joint's spring, solved implicitly by
  //   Box3D's soft step, so it is stable at any stiffness. Box3D sets springs in Hertz relative to
  //   the joint's effective mass; set_joint_spring converts the servo's N*m/rad once, at the boundary.
  // * the stall torque: the error is limited so that K x error never exceeds it (a Dynamixel's
  //   duty cycle saturates the same way).
  // * friction: a motor at speed 0 whose maximum torque is the friction (Erin's joint friction).
  const f32 q = world.joint_angle(joint);
  const f32 k = max_of(1e-6f, stiffness);
  const f32 reach = torque > 0 ? torque / k : 1e9f;
  world.set_joint_spring(joint, q + clamp(target - q, -reach, reach), k, max_of(0.0f, damping));
  world.set_joint_motor(joint, friction > 0, 0, max_of(0.0f, friction));
}


namespace {
const ServoMotor* builtin_motor(std::string_view name) {
  // Rhoban BAM @ 62bd8ce, bam/params/xl330/m6.json (the plastic XL330-M288), with the firmware gain and
  // the battery as pollen-robotics/microduck_rl @ b02fdea runs it (scripts/infer_policy.py: kp 200,
  // 7.4 V, sag 0.1 V per N*m down to 6 V, no current limit) and the XL330's own constants
  // (bam/dynamixel/actuator.py: 4096 counts per turn, kp divisor 256, PWM limit 885).
  static const ServoMotor xl330{"xl330-m6", "Rhoban BAM 62bd8ce params/xl330/m6.json; microduck_rl b02fdea", "xl330",
                                0.36601349688984386f, 2.8113923539223227f,
                                200.0f, (4096.0f / (2 * 3.14159265358979f)) / (256.0f * 885.0f), 1.0f,
                                7.4f, 6.0f, 0.1f,
                                0.004771183165566f, 0.004676345799486616f,
                                0.2667860954283698f, 8.515871897059342e-06f,
                                1.0722918395099123e-05f, 0.08077928978935671f,
                                0.009972471242139415f, 0.004902565732332559f,
                                2.890372094130307f, 8.683259907618984f,
                                0.005359668274599504f,
                                // scripts/infer_policy.py: BAM_STIFF_SOLREF_FRICTION (-5e4, -200) and
                                // BAM_STIFF_SOLIMP_FRICTION (0.99, 0.9999, ...): B = 200 / 0.9999, d = 0.99
                                200.0f / 0.9999f, 0.99f};
  // A Feetech HD-1910 (HLS1910): LuwuDynamics/xgoduck_rl @ a4c78aa (Apache-2.0),
  // src/mjlab_microduck/robot/xgoduck/params/1910_m6.json - BAM's fit of the servo on its STS3215
  // firmware law, read here digit for digit - with the firmware gain and battery as that repository
  // trains with it (robot/xgoduck_constants.py: kp_fw 5, 7.4 V; the sag itself is drawn in training,
  // 0-0.2 V per N*m, and is 0 here) and the STS3215's own constants
  // (bam/feetech/actuator.py at Rhoban BAM 62bd8ce, the same file as in that repository's vendored
  // BAM: duty 0.166 per rad and P, times the fitted error_gain_ratio; PWM limit 0.97; the internal
  // goal slewed at the file's max_velocity, 100 rad/s - set there, not fitted: "max_velocity=100
  // disables the firmware goal-slew", xgoduck_constants.py; half a radian per 5 ms step). The friction
  // row is BAM's stiff one, as for the XL330 (bam/mjlab.py BamActuatorCfg.stiff_frictionloss, on by
  // default there). The battery's floor under load is the robot's, not the servo's: the Micro Duck's
  // (6 V, as for the XL330; the XgoDuck's own battery has 7 V).
  // (The fit's q_offset is the bench's encoder offset, bam/simulate.py only. Its command_delay is what
  // the identification found on its bench; training does not read it - the bus delay is the profile's.)
  static const ServoMotor hd1910{"hd1910-m6", "LuwuDynamics xgoduck_rl a4c78aa params/1910_m6.json; Rhoban BAM 62bd8ce feetech/actuator.py", "hd1910",
                                 0.6237611235393989f, 4.910191564179625f,
                                 5.0f, 0.166f * 1.321738701681577f, 0.97f,
                                 7.4f, 6.0f, 0.0f,
                                 0.015803365327573494f, 0.009590058942953754f,
                                 0.06851344455161522f, 0.15822186020023804f,
                                 0.12202539397513879f, 0.07862542939514451f,
                                 0.001967982142115035f, 0.0008854091803780388f,
                                 0.946465692532126f, 1.5220506664931566f,
                                 0.0003101648214055195f,
                                 200.0f / 0.9999f, 0.99f,
                                 100.0f};
  // The same servo, fitted a second time: the same repository's params/roulade/1910_m6.json (the same
  // bytes as robot/xgoduck_roller/1910_m6.json), which none of its trainings reads. The two fits agree
  // on the stiffness at P 5 (1.03 and 1.02 N*m/rad) and differ in the rest: 1.13 instead of 0.94 N*m at
  // stall, three times the friction per N*m of motor torque. Here so that a servo that was measured
  // (robot/bam_bench.h) can be held against both, and a network against a servo that is not the one it
  // was trained on. Firmware, battery and friction row as above.
  static const ServoMotor hd1910_b{"hd1910-m6-b", "LuwuDynamics xgoduck_rl a4c78aa params/roulade/1910_m6.json; Rhoban BAM 62bd8ce feetech/actuator.py", "hd1910",
                                   0.5902751281248466f, 3.873416730120185f,
                                   5.0f, 0.166f * 1.094087993482008f, 0.97f,
                                   7.4f, 6.0f, 0.0f,
                                   0.013650829169246578f, 6.809781750384922e-09f,
                                   0.22486490009385338f, 0.12430089061191386f,
                                   1.976437354908368e-06f, 0.2899395727280123f,
                                   0.0033279821079753363f, 0.001790096486000897f,
                                   0.9999969764758595f, 1.00000668079038f,
                                   0.007757596996348061f,
                                   200.0f / 0.9999f, 0.99f,
                                   100.0f};
  if (name == xl330.name) return &xl330;
  if (name == hd1910.name) return &hd1910;
  if (name == hd1910_b.name) return &hd1910_b;
  return nullptr;
}
}  // namespace

const ServoMotor* servo_motor(std::string_view name) {
  if (const ServoMotor* m = builtin_motor(name)) return m;
  const FitEntry* e = find_fit(name);
  return e ? &e->motor : nullptr;
}

ServoTorque servo_motor_torque(const ServoMotor& m, const ServoMotorState& st, f32 vin, f32 duty, f32 speed) {
  ServoTorque t;
  t.asked = m.kt * (vin * duty) / m.resistance - m.kt * m.kt * speed / m.resistance;
  // The simulator's ceiling: no more than the stall torque at the battery (ServoMotorState::voltage_limit).
  // The back-EMF of a rotor driven against a saturated motor would ask for more.
  const f32 ceiling = (st.voltage_limit > 0 ? st.voltage_limit : st.voltage > 0 ? st.voltage : m.vin) * m.kt / m.resistance;
  t.given = clamp(t.asked, -ceiling, ceiling);
  return t;
}

f32 servo_motor_step(physics::World& world, const physics::Joint& joint, f32 target, const ServoMotor& m, ServoMotorState& st, f32 bus_load, f32 scale,
                     f32 step, f32 invweight) {
  // The joint in real units: Box3D holds it at the similarity scale (lengths x S, time x sqrt S).
  const f32 S = scale > 0 ? scale : 1.0f, s4 = S * S * S * S, rs = std::sqrt(S);
  // With gear play (physics::World::JointPlay) the motor's side and the link's differ: back-EMF and
  // friction are the rotor's (its own speed); the firmware's loop closes on the encoder, which sits
  // at the link.
  const bool geared = world.joint_armature(joint) > 0;
  const bool play = geared && world.joint_has_play(joint);
  const f32 q = world.joint_angle(joint) - (play && st.encoder_at_motor ? world.joint_play_angle(joint) : 0.0f);
  const f32 dq = (play ? world.joint_rotor_speed(joint) : world.joint_speed(joint)) * rs;
  const f32 h = step / rs;
  // What gravity, contacts and the rest of the robot did to the joint over the last step: what turned
  // it, less what the motor and the friction gave - both as their mean over the step. (BAM reads
  // this from MuJoCo: -qfrc_bias + qfrc_constraint without the joint's own friction, which is row j
  // of M q'' less the actuator, the damping and the friction. World::joint_inertial_torque is that
  // row: everything beyond the joint about its hinge, and the rotor.)
  // (The damping of a geared joint's rotor is taken implicitly, World::set_joint_drive: over the last
  // step it gave its coefficient times the speed the step ended with.)
  const f32 friction_given = (geared ? world.joint_friction_torque(joint) : world.joint_motor_torque(joint)) / s4;
  const f32 viscous_given = geared ? -m.friction_viscous * dq : st.viscous;
  st.external = st.running && h > 0 ? world.joint_inertial_torque(joint) / s4 - st.motor - viscous_given - friction_given : 0.0f;
  // The gearbox's friction budget (bam/model.py compute_frictions, model m6: load dependent,
  // directional, Stribeck, quadratic), from the last step's torques as BAM takes them.
  const f32 tm = st.motor, te = st.external;
  const f32 gearbox = std::fabs(te * m.load_external - tm * m.load_motor);
  const f32 gearbox_still = std::fabs(te * m.load_external_stribeck - tm * m.load_motor_stribeck);
  const f32 still = kern::dm::exp(-kern::dm::pow(std::fabs(dq / m.speed_stribeck), m.alpha));  // 1 at rest .. 0 moving
  f32 friction = m.friction_base + gearbox + still * (m.friction_stribeck + gearbox_still);
  if ((te > 0) != (tm > 0) && te != 0 && tm != 0) {  // motor against load
    if (std::fabs(te) < std::fabs(tm)) friction += still * m.load_external_quad * te * te;
    if (std::fabs(te) > std::fabs(tm)) friction += still * m.load_motor_quad * tm * tm;
  }
  friction *= st.friction_scale;  // (this unit's gearbox: training draws it, as Pollen's FrictionDRBamActuator)
  // The firmware and the motor (bam/actuator.py VoltageControlledActuator).
  const f32 vin = max_of(m.vin_min, (st.voltage > 0 ? st.voltage : m.vin) - (st.voltage_drop >= 0 ? st.voltage_drop : m.vin_drop) * bus_load);
  // A Feetech closes its loop on an internal goal that follows the command at most `slew` rad/s
  // (bam/feetech/actuator.py compute_control: q_target_smooth, clamped about its last value). The goal
  // starts where the servo stands: a robot set down in a pose is not pulled toward angle 0 first.
  // (BAM creates the goal at 0 on its bench, where the arm starts at 0 - the same there; a training
  // on mjlab keeps the last episode's goal, which fanhao375/microduck-replica replaces by the joint's
  // angle at each reset for the same reason, software/training/docs/hd1910-baseline.md.)
  if (m.slew > 0) {
    if (!st.running) st.goal = q;
    st.goal = clamp(target, st.goal - m.slew * h, st.goal + m.slew * h);
  }
  const f32 goal = m.slew > 0 ? st.goal : target;
  const f32 duty = clamp((goal - q) * (st.gain > 0 ? st.gain : m.kp) * m.error_gain, -m.max_pwm, m.max_pwm);
  const ServoTorque motor = st.off ? ServoTorque{} : servo_motor_torque(m, st, vin, duty, dq);
  const f32 asked = motor.asked, torque = motor.given;
  const f32 viscous = -m.friction_viscous * dq;
  world.set_joint_spring(joint, 0, 0, 0);
  if (geared) world.set_joint_drive(joint, torque * s4, m.friction_viscous * s4 * rs);   // the motor and its viscous friction: on the rotor
  else world.apply_joint_torque(joint, (torque + viscous) * s4);
  if (geared) {
    // As Pollen's simulator applies the budget (bam/mujoco.py writes dof_frictionloss): MuJoCo's
    // frictionloss, solved once per step with the robot's joints and contacts and held over the step.
    const f32 inertia = world.joint_axial_inertia(joint) / (s4 * S);
    const f32 weight = invweight > 0 ? invweight : (inertia > 0 ? 1 / inertia : 0.0f);
    const f32 softness = (1 - m.friction_impedance) / m.friction_impedance * weight;  // 1/(kg*m^2), real
    world.set_joint_motor(joint, false, 0, 0);
    world.set_joint_friction(joint, friction * s4, m.friction_rate / rs, softness / (s4 * S));
  } else {
    world.set_joint_motor(joint, true, 0, friction * s4);
  }
  st.speed = dq;
  st.motor_before = tm;
  st.friction = friction;
  st.motor = torque;
  st.asked = asked;
  st.viscous = viscous;
  st.running = true;
  return torque;
}

}  // namespace kern::game
