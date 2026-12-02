// Calibration of the digital twin (kalibrierung.h, docs/kalibrierung.md).
#include "kern/lehrer/kalibrierung.h"

#include <cmath>
#include <limits>
#include "kern/gfx/renderer.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "kern/game/walker.h"
#include "kern/game/robot_similarity.h"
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
    else if (k == "open_circuit_voltage") log.open_circuit_voltage=v;
    else if (k == "gain_scale") log.gain_scale=static_cast<f32>(v);
  }
  const auto columns=rows.empty()?0:rows.front().size();
  for (const auto& r : rows) {
    if ((columns!=3 && columns!=6 && columns!=8) || r.size()!=columns) {
      if (error) *error="use consistently 3, 6 (speed,voltage,enabled), or 8 columns";
      return false;
    }
    for (f64 v:r) if (std::fabs(v)>std::numeric_limits<f32>::max()) {
      if (error) *error="value outside Float32 range";
      return false;
    }
    if (r.size()==6) {
      if (r[4]<0 || r[4]>1000 || (r[5]!=0 && r[5]!=1)) {
        if (error) *error="invalid recorded terminal voltage or torque-enable flag";
        return false;
      }
      log.measured_speed.push_back(static_cast<f32>(r[3]));
      log.measured_voltage.push_back(static_cast<f32>(r[4]));
      log.powered.push_back(static_cast<u8>(r[5]));
    }
    if (r.size()==8) {
      if (std::fabs(r[4])>1 || !(r[5]>0)) {
        if (error) *error="invalid measured PWM or bus voltage";
        return false;
      }
      log.electrical.push_back({r[3],r[4],r[5],r[6],r[7]});
    }
    if (r[0]<0 || (!log.time.empty() && !(static_cast<f32>(r[0])>log.time.back()))) {
      if (error) *error = "time goes backwards";
      return false;
    }
    log.time.push_back(static_cast<f32>(r[0]));
    log.target.push_back(static_cast<f32>(r[1]));
    log.angle.push_back(static_cast<f32>(r[2]));
  }
  if (log.time.size() < 2 || !(log.load.mass>0) || !(log.load.arm>=0) || !(log.load.inertia>=0) ||
      !std::isfinite(log.load.mass) || !std::isfinite(log.load.arm) || !std::isfinite(log.load.inertia) ||
      !std::isfinite(log.gain_scale) || !(log.gain_scale>0) ||
      !std::isfinite(log.open_circuit_voltage) || log.open_circuit_voltage<0) {
    if (error) *error = log.time.size() < 2 ? "too few samples" : "bad load";
    return false;
  }
  out = std::move(log);
  return true;
}

std::string servo_log_csv(const ServoLog& log) {
  std::string s;
  char buf[320];
  const bool extended=log.electrical.size()==log.time.size() && !log.electrical.empty();
  const bool recorded=log.measured_speed.size()==log.time.size() && log.measured_voltage.size()==log.time.size() &&
                      log.powered.size()==log.time.size() && !log.powered.empty();
  std::snprintf(buf,sizeof buf,"# mass %.9g\n# arm %.9g\n# inertia %.9g\n# horizontal %d\n",log.load.mass,log.load.arm,
                log.load.inertia,log.load.horizontal_axis?1:0);
  s+=buf;
  if (log.open_circuit_voltage>0) {
    std::snprintf(buf,sizeof buf,"# open_circuit_voltage %.17g\n",log.open_circuit_voltage);
    s+=buf;
  }
  if (log.gain_scale!=1) {
    std::snprintf(buf,sizeof buf,"# gain_scale %.9g\n",log.gain_scale); s+=buf;
  }
  s+=extended?"time,target,angle,speed,pwm,voltage,motor_current,bus_current\n":
     recorded?"time,target,angle,speed,voltage,enabled\n":"time,target,angle\n";
  for (std::size_t i=0;i<log.time.size();++i) {
    std::snprintf(buf,sizeof buf,"%.9g,%.9g,%.9g",log.time[i],log.target[i],log.angle[i]);
    s+=buf;
    if (extended) {
      const auto& m=log.electrical[i];
      std::snprintf(buf,sizeof buf,",%.17g,%.17g,%.17g,%.17g,%.17g",m.speed,m.pwm,m.voltage,m.motor_current,m.bus_current);
      s+=buf;
    } else if (recorded) {
      std::snprintf(buf,sizeof buf,",%.9g,%.9g,%d",log.measured_speed[i],log.measured_voltage[i],static_cast<int>(log.powered[i]));
      s+=buf;
    }
    s+='\n';
  }
  return s;
}

namespace {
std::vector<f32> simulate_physical_rig(const game::ServoProfile& profile,const ServoLog& log) {
  game::ServoProfile p=profile;
  p.stiffness*=log.gain_scale;
  game::Level level=log.rig->level;
  auto* output=level.find(log.rig->output);
  if (!output || log.rig->joint>=output->joints.size()) return {};
  auto& joint=output->joints[log.rig->joint];
  // The declared mechanical rig must be a physical transmission, not a
  // disguised direct-drive body with an unimplemented armature.
  if (!game::gear_train_info(level,*output,joint).valid || !game::apply_servo_profile(joint,p)) return {};
  const game::RobotSimilarity units(joint.servo_scale);
  if (!units.valid()) return {};
  if (log.open_circuit_voltage>0) joint.servo_electrical.supply_voltage=static_cast<f32>(log.open_circuit_voltage);
  // A bench is driven by the logged commands, never by a game controller.
  for (const auto& a:level.actors) if (a.controller || a.logic) return {};
  if (!level.logic.empty()) return {};
  Renderer renderer; renderer.set_headless();
  game::GameWorld world(renderer);
  if (!world.start(level,game::SimMode::simulate)) return {};
  f32 angle=0,speed=0;
  if (!world.servo_measurement(log.rig->output,log.rig->joint,angle,speed) ||
      std::fabs(angle-log.angle.front())>1e-4f) return {};
  if (!log.measured_speed.empty() && std::fabs(speed*units.time-log.measured_speed.front())>1e-3f) return {};
  // Recorded supply is the voltage at the actuator. It is not the unloaded
  // supply voltage; no second estimated sag may be applied.
  if (!log.measured_voltage.empty()) {
    std::size_t servos=0;
    for (const auto& a:level.actors) for (const auto& j:a.joints) servos+=j.servo;
    if (servos!=1) return {};
  }
  const f64 dt=1.0/(static_cast<f64>(clamp(level.world.step_hz,15.0f,480.0f))*units.time);
  std::vector<f32> out(log.time.size(),angle);
  std::size_t next=0,command=0;
  while (next<log.time.size() && log.time[next]<=0) ++next;
  // No state is teleported to fit data. Sample on the same fixed-step grid
  // as the actual runtime; each measurement must match that time grid.
  for (u64 tick=0;next<log.time.size();++tick) {
    const f64 now=tick*dt;
    while (command+1<log.time.size() && log.time[command+1]<=now+1e-6) ++command;
    if (log.powered.empty()) {
      if (!world.set_servo_target(log.rig->output,log.rig->joint,log.target[command])) return {};
    } else if (!world.set_servo_input(log.rig->output,log.rig->joint,log.target[command],
                   log.powered[command]!=0,log.measured_voltage[command])) return {};
    world.step_once();
    if (!world.servo_measurement(log.rig->output,log.rig->joint,angle,speed)) return {};
    const f64 after=(tick+1)*dt;
    while (next<log.time.size() && log.time[next]<=after+1e-6) {
      if (std::fabs(log.time[next]-after)>1e-5) return {};
      out[next++]=angle;
    }
  }
  return out;
}
} // namespace

std::vector<f32> simulate_servo(const game::ServoProfile& p, const ServoLog& log) {
  if (log.time.empty() || log.target.size()!=log.time.size() || log.angle.size()!=log.time.size() ||
      !std::isfinite(log.gain_scale) || !(log.gain_scale>0) ||
      !std::isfinite(log.load.mass) || !(log.load.mass>0) ||
      !std::isfinite(log.load.arm) || !(log.load.arm>=0) ||
      !std::isfinite(log.load.inertia) || !(log.load.inertia>=0)) return {};
  const bool recorded=!log.powered.empty()||!log.measured_speed.empty()||!log.measured_voltage.empty();
  if (recorded && (log.powered.size()!=log.time.size()||log.measured_speed.size()!=log.time.size()||
                   log.measured_voltage.size()!=log.time.size()||!log.electrical.empty()||log.time.front()!=0)) return {};
  for (std::size_t n=0;n<log.time.size();++n) {
    if (recorded && (!std::isfinite(log.measured_speed[n])||!std::isfinite(log.measured_voltage[n])||
                    log.measured_voltage[n]<0||log.measured_voltage[n]>1000||log.powered[n]>1)) return {};
    if (!std::isfinite(log.time[n]) || !std::isfinite(log.target[n]) || !std::isfinite(log.angle[n]) ||
        log.time[n]<0 || (n>0 && !(log.time[n]>log.time[n-1]))) return {};
  }
  if (log.rig) {
    if (log.time.front()!=0) return {};
    return simulate_physical_rig(p,log);
  }
  // A point-load source model has no measured positive central inertia.
  // Never silently fall back to the token collider's computed mass tensor.
  if (!(log.load.inertia>0)) return {};
  // The rig at the walker scale, with the walker's step rate, sub-steps and servo-joint softness
  // (GameWorld builds servo joints so), the servo law of the robot (game::servo_step).
  using namespace physics;
  const game::RobotSimilarity units(kS);
  const f32 s = units.length, s3 = units.mass, s4 = units.torque, s5 = units.inertia, rs = units.time;
  const f32 hz = game::kWalkerStepHz;
  const i32 substeps = game::kWalkerSubsteps;
  World w;
  WorldSettings ws;
  ws.enable_sleep = false;
  ws.gravity = log.load.horizontal_axis ? Vec3{0, 0, -9.80665f} : Vec3{0, 0, 0};
  w.create(ws);
  BodySettings bs;
  bs.type = BodyType::fixed;
  const Body base = w.create_body(bs);
  const Vec3 axis{0, 1, 0};
  const f32 a0 = log.angle.empty() ? 0.0f : log.angle[0];
  BodySettings ls;
  ls.rotation = Quat::axis_angle(axis, a0);
  if (recorded) ls.angular_velocity=axis*(log.measured_speed.front()/rs); // initial condition only
  ls.enable_sleep = false;
  const Body link = w.create_body(ls);
  ShapeSettings sh;  // a token shape (it touches nothing); the mass comes from the load
  sh.kind = ShapeKind::sphere;
  sh.radius = 0.005f * s;
  sh.center = Vec3{0, 0, -log.load.arm} * s;
  sh.material.mask_bits = 0;
  w.create_shape(link, sh);
  // Only measured rigid-body inertia. The missing generalized rotor inertia
  // is a release blocker, not a calibration parameter or a body mass patch.
  const f32 i0 = log.load.inertia;
  f32 inertia[6] = {i0, i0, i0, 0, 0, 0};
  for (f32& v : inertia) v *= s5;
  w.set_mass_data(link, log.load.mass * s3, Vec3{0, 0, -log.load.arm} * s, inertia);
  JointSettings j;
  j.body_a = base;
  j.body_b = link;
  j.frame_a = frame_from_axis({}, axis, false);
  j.frame_b = frame_from_axis({}, axis, false);
  j.constraint_hertz = min_of(240.0f, 0.5f * hz * static_cast<f32>(substeps));
  j.constraint_damping_ratio = 2;
  const Joint joint = w.create_joint(j);
  // Same controller, electrical supply and delay rings as GameWorld.
  const f32 dt=step_seconds();
  game::ServoActuatorConfig motor;
  motor.stiffness=p.stiffness*log.gain_scale*s4; motor.damping=p.damping*s4*rs;
  motor.friction=p.friction*s4; motor.torque=p.torque*s4;
  motor.loss=game::scale_servo_loss(p.loss,s4,rs);
  motor.electrical=p.electrical; motor.scale=kS; motor.delay=p.delay;
  motor.previous_motor_load=p.previous_motor_load;
  if (log.open_circuit_voltage>0) motor.electrical.supply_voltage=static_cast<f32>(log.open_circuit_voltage);
  game::ServoState state;
  std::vector<f32> out(log.time.size(), a0);
  std::size_t k_out = 0, k_cmd = 0;
  while (k_out < log.time.size() && log.time[k_out] <= 0) ++k_out;
  const f32 t_end = log.time.back();
  for (i32 n = 0; k_out<log.time.size() && static_cast<f32>(n) * dt <= t_end + dt; ++n) {
    const f32 sent=static_cast<f32>(n)*dt;
    while (k_cmd+1<log.time.size() && log.time[k_cmd+1]<=sent+1e-6f) ++k_cmd;
    const f32 target=log.target[k_cmd];
    w.step_controlled(1.0f/hz,substeps,[&](f32 slice) {
      const f64 supply=recorded ? log.measured_voltage[k_cmd] :
          game::servo_supply_voltage(motor.electrical,state.electrical.bus_current);
      game::servo_step(w,joint,base,link,axis,target,motor,state,slice,supply,{},slice,
                       !recorded || log.powered[k_cmd]!=0);
    });
    const f32 now = static_cast<f32>(n + 1) * dt;
    const f32 q = w.joint_angle(joint);
    if (!std::isfinite(q)) return {};
    while (k_out < log.time.size() && log.time[k_out] <= now + 1e-6f) out[k_out++] = q;
  }
  return k_out==log.time.size()?out:std::vector<f32>{};
}

f32 servo_error(const game::ServoProfile& p, const ServoLog& log) {
  const std::vector<f32> sim = simulate_servo(p, log);
  if (sim.empty() || sim.size()!=log.angle.size()) return std::numeric_limits<f32>::infinity();
  f64 e=0;
  for (std::size_t i=0;i<sim.size();++i) {
    const f64 delta=static_cast<f64>(sim[i])-log.angle[i];
    if (!std::isfinite(delta)) return std::numeric_limits<f32>::infinity();
    e+=delta*delta;
  }
  return static_cast<f32>(std::sqrt(e/static_cast<f64>(sim.size())));
}

ServoElectricalFit fit_servo_electrical(const std::vector<ServoLog>& logs) {
  ServoElectricalFit out;
  f64 ii=0,ww=0,iw=0,ui=0,uw=0,bb=0,bv=0;
  for (const ServoLog& log:logs) {
    if (!log.electrical.empty() && log.electrical.size()!=log.time.size()) {
      out.error="incomplete electrical measurement series"; return out;
    }
    for (const auto& m:log.electrical) {
      if (!std::isfinite(m.speed)||!std::isfinite(m.pwm)||std::fabs(m.pwm)>1||
          !std::isfinite(m.voltage)||m.voltage<=0||!std::isfinite(m.motor_current)||!std::isfinite(m.bus_current)) {
        out.error="invalid electrical measurement"; return out;
      }
      const f64 u=m.voltage*m.pwm,i=m.motor_current,w=m.speed;
      ii+=i*i; ww+=w*w; iw+=i*w; ui+=u*i; uw+=u*w; ++out.samples;
      if (log.open_circuit_voltage>0 && m.bus_current>0) {
        bb+=m.bus_current*m.bus_current;
        bv+=m.bus_current*(log.open_circuit_voltage-m.voltage);
        ++out.bus_samples;
      }
    }
  }
  if (out.samples==0) { out.error="no measured PWM/current/voltage/speed"; return out; }
  const f64 determinant=ii*ww-iw*iw;
  if (out.samples<2 || !(determinant>1e-10*ii*ww)) {
    out.error="current and speed excitation are not independently identifiable"; return out;
  }
  out.resistance=(ui*ww-uw*iw)/determinant;
  out.back_emf=(uw*ii-ui*iw)/determinant;
  if (!(out.resistance>0 && out.back_emf>0) || !std::isfinite(out.resistance) || !std::isfinite(out.back_emf)) {
    out.error="nonphysical fitted winding parameters"; return out;
  }
  out.valid=true;
  if (out.bus_samples>=2 && bb>0) {
    out.bus_resistance=bv/bb;
    out.bus_valid=std::isfinite(out.bus_resistance) && out.bus_resistance>=0;
  }
  f64 e=0,be=0;
  for (const ServoLog& log:logs) for (const auto& m:log.electrical) {
    const f64 delta=m.voltage*m.pwm-out.resistance*m.motor_current-out.back_emf*m.speed;
    e+=delta*delta;
    if (out.bus_valid && log.open_circuit_voltage>0 && m.bus_current>0) {
      const f64 bd=log.open_circuit_voltage-out.bus_resistance*m.bus_current-m.voltage;
      be+=bd*bd;
    }
  }
  out.voltage_rms=std::sqrt(e/static_cast<f64>(out.samples));
  if (out.bus_valid) out.bus_voltage_rms=std::sqrt(be/static_cast<f64>(out.bus_samples));
  return out;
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

/// The fitted parameters, x = 0 at `start`: the four gains as logarithms of their ratio to the start
/// (a factor e per unit), the delay in 10 ms units.
game::ServoProfile from_x(const game::ServoProfile& start, const std::vector<f64>& x, bool electrical) {
  game::ServoProfile p = start;
  auto g = [&](f32 v, f64 xi) { return static_cast<f32>(v * kern::dm::exp(clamp(xi, -4.0, 4.0))); };
  p.stiffness=g(start.stiffness,x[0]);
  if (!electrical) {
    p.damping=g(max_of(start.damping,1e-6f),x[1]);
    p.torque=g(start.torque,x[3]);
  }
  p.friction=g(max_of(start.friction,1e-6f),x[electrical?1:2]);
  p.loss=game::vary_servo_friction(start.loss,p.friction/max_of(start.friction,1e-6f));
  p.delay=static_cast<f32>(clamp(start.delay+0.01*x[electrical?2:4],0.0,0.2));
  return p;
}

}  // namespace

CalibrationReport calibrate_servo(const game::ServoProfile& start, const std::vector<ServoLog>& fit, const std::vector<ServoLog>& holdout,
                                  i32 generations, u64 seed, i32 threads) {
  CalibrationReport rep;
  rep.profile=start;
  rep.electrical=fit_servo_electrical(fit);
  bool has_electrical=false;
  for (const ServoLog& log:fit) has_electrical|=!log.electrical.empty();
  if (fit.empty() || (has_electrical && !rep.electrical.valid)) {
    rep.valid=false; rep.error=fit.empty()?"no fit logs":rep.electrical.error; return rep;
  }
  if (rep.electrical.bus_samples>=2 && !rep.electrical.bus_valid) {
    rep.valid=false; rep.error="nonphysical fitted bus resistance"; return rep;
  }
  game::ServoProfile initial=start;
  if (rep.electrical.valid) {
    const f64 gain=start.stiffness/start.torque;
    const f64 kt=rep.electrical.back_emf, r=rep.electrical.resistance;
    initial.electrical.torque_constant=static_cast<f32>(kt);
    initial.torque=static_cast<f32>(initial.electrical.nominal_voltage*kt/r);
    initial.damping=static_cast<f32>(kt*kt/r);
    initial.stiffness=static_cast<f32>(gain*initial.torque);
    if (rep.electrical.bus_valid) initial.electrical.supply_resistance=static_cast<f32>(rep.electrical.bus_resistance);
    if (!game::valid_servo_electrical(initial.electrical)||!std::isfinite(initial.torque)||
        !(initial.torque>0)||!std::isfinite(initial.damping)||!std::isfinite(initial.stiffness)) {
      rep.valid=false; rep.error="electrical fit outside valid profile range"; return rep;
    }
  }
  rep.fit_rms_before = rms_over(start, fit);
  rep.holdout_rms_before = rms_over(start, holdout);
  if (!std::isfinite(rep.fit_rms_before)||!std::isfinite(rep.holdout_rms_before)) {
    rep.valid=false; rep.error="bench replay invalid: check physical model, starting angle and exact time grid"; return rep;
  }
  const ParallelFor run = thread_pool(max_of(1, threads));
  const CmaesResult r = cmaes_minimise(
      std::vector<f64>(rep.electrical.valid?3:5,0.0), 0.5, generations, seed,
      [&](const std::vector<std::vector<f64>>& xs, std::vector<f64>& costs) {
        run(static_cast<i32>(xs.size()), [&](i32 i) {
          costs[static_cast<std::size_t>(i)] = rms_over(from_x(initial,xs[static_cast<std::size_t>(i)],rep.electrical.valid),fit);
        });
      },
      12);
  rep.profile=from_x(initial,r.best,rep.electrical.valid);
  rep.profile.source = "calibrated on " + std::to_string(fit.size()) + " bench log(s) from " + start.name;
  rep.fit_rms = rms_over(rep.profile, fit);
  rep.holdout_rms = rms_over(rep.profile, holdout);
  rep.evaluations = r.evaluations;
  if (!std::isfinite(rep.fit_rms)||!std::isfinite(rep.holdout_rms)) {
    rep.valid=false; rep.error="calibrated profile did not replay the bench";
  }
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
    for (f64 v:r) if (!std::isfinite(v)||std::fabs(v)>std::numeric_limits<f32>::max()) {
      if (error) *error="robot log value outside finite Float32 range";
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

namespace {
bool valid_robot_log(const RobotLog& log) {
  if (log.action.empty() || log.action.size()!=log.observation.size() ||
      log.action.size()>static_cast<std::size_t>(std::numeric_limits<i32>::max()-1)) return false;
  for (std::size_t t=0;t<log.action.size();++t) {
    if (log.action[t].size()!=kActions || log.observation[t].size()!=kObs) return false;
    for (f32 v:log.action[t]) if (!std::isfinite(v)) return false;
    for (f32 v:log.observation[t]) if (!std::isfinite(v)) return false;
  }
  return true;
}

using Probe=game::GameWorld::WalkerProbe;
bool finite_probe(const Probe& p) {
  const auto finite_vec=[](Vec3 v) { return std::isfinite(v.x)&&std::isfinite(v.y)&&std::isfinite(v.z); };
  if (!finite_vec(p.position)||!finite_vec(p.velocity)||!finite_vec(p.spin)||!finite_vec(p.gravity)) return false;
  const auto& q=p.rotation;
  const f64 n=static_cast<f64>(q.x)*q.x+static_cast<f64>(q.y)*q.y+
              static_cast<f64>(q.z)*q.z+static_cast<f64>(q.w)*q.w;
  if (!std::isfinite(n)||n<0.99||n>1.01) return false;
  for (i32 j=0;j<kActions;++j) if (!std::isfinite(p.joint[j])||!std::isfinite(p.joint_speed[j])) return false;
  return std::isfinite(p.foot_height[0])&&std::isfinite(p.foot_height[1]);
}
void accumulate(ConvergenceDelta& d,const Probe& a,const Probe& b) {
  const f64 x=static_cast<f64>(a.position.x)-b.position.x;
  const f64 y=static_cast<f64>(a.position.y)-b.position.y;
  const f64 z=static_cast<f64>(a.position.z)-b.position.z;
  const f64 p=std::sqrt(x*x+y*y+z*z);
  d.position_rms+=p*p; d.position_max=max_of(d.position_max,p);
  // Quaternion sign does not change the rotation. Chord distance avoids acos
  // precision loss for nearly identical rotations. Normalize both in Float64.
  const auto norm=[](Quat q) {
    return std::sqrt(static_cast<f64>(q.x)*q.x+static_cast<f64>(q.y)*q.y+
                     static_cast<f64>(q.z)*q.z+static_cast<f64>(q.w)*q.w);
  };
  const f64 na=norm(a.rotation), nb=norm(b.rotation);
  const f64 v[4]={a.rotation.x/na,a.rotation.y/na,a.rotation.z/na,a.rotation.w/na};
  const f64 w[4]={b.rotation.x/nb,b.rotation.y/nb,b.rotation.z/nb,b.rotation.w/nb};
  f64 minus=0,plus=0;
  for (int i=0;i<4;++i) { minus+=(v[i]-w[i])*(v[i]-w[i]); plus+=(v[i]+w[i])*(v[i]+w[i]); }
  const f64 angle=4*std::asin(clamp(0.5*std::sqrt(min_of(minus,plus)),0.0,1.0));
  d.orientation_rms+=angle*angle; d.orientation_max=max_of(d.orientation_max,angle);
  for (i32 j=0;j<kActions;++j) {
    const f64 q=std::fabs(static_cast<f64>(a.joint[j])-b.joint[j]);
    const f64 s=std::fabs(static_cast<f64>(a.joint_speed[j])-b.joint_speed[j]);
    d.joint_rms+=q*q; d.joint_max=max_of(d.joint_max,q);
    d.speed_rms+=s*s; d.speed_max=max_of(d.speed_max,s);
    d.joint_max_each[j]=max_of(d.joint_max_each[j],q);
  }
  if (a.foot_contact[0]!=b.foot_contact[0] || a.foot_contact[1]!=b.foot_contact[1] ||
      a.self_contact!=b.self_contact || a.body_contact!=b.body_contact) ++d.contact_mismatches;
}
void finish_delta(ConvergenceDelta& d,f64 n) {
  d.position_rms=std::sqrt(d.position_rms/n);
  d.orientation_rms=std::sqrt(d.orientation_rms/n);
  d.joint_rms=std::sqrt(d.joint_rms/(n*kActions));
  d.speed_rms=std::sqrt(d.speed_rms/(n*kActions));
}
} // namespace

ConvergenceReport audit_robot_convergence(const RobotLog& log,const game::ServoProfile& servo,
                                          const game::Level* physical) {
  ConvergenceReport r;
  if (!valid_robot_log(log)) { r.error="invalid complete robot action/observation log"; return r; }
  const i32 slices[]={16,32,64};
  std::unique_ptr<DuckEnv> env[3];
  for (int i=0;i<3;++i) {
    env[i]=std::make_unique<DuckEnv>(make_stand_task(),1,game::kWalkerSubsteps);
    env[i]->task().randomize=false;
    env[i]->servo=servo;
    if (physical && !env[i]->set_physical_model(*physical,&r.error)) return r;
    if (!env[i]->set_validation_substeps(slices[i])) { r.error="invalid validation refinement"; return r; }
    env[i]->reset();
    if (!env[i]->ready()) { r.error="robot reset failed at "+std::to_string(slices[i])+" slices"; return r; }
  }
  for (std::size_t t=0;t<=log.action.size();++t) {
    Probe p[3];
    for (int i=0;i<3;++i) {
      if (!env[i]->ready() || env[i]->steps()!=static_cast<i32>(t) ||
          !env[i]->world().walker_probe(env[i]->duck(),p[i]) || !finite_probe(p[i])) {
        r.error="invalid state at tick "+std::to_string(t)+", slices "+std::to_string(slices[i]);
        return r;
      }
    }
    accumulate(r.coarse,p[0],p[1]); accumulate(r.fine,p[1],p[2]); ++r.samples;
    if (t==log.action.size()) break;
    for (auto& e:env) e->step(log.action[t].data());
  }
  finish_delta(r.coarse,static_cast<f64>(r.samples));
  finish_delta(r.fine,static_cast<f64>(r.samples));
  r.valid=true;
  return r;
}

LogDelta compare_robot_log(const RobotLog& log, const game::ServoProfile& servo,const game::Level* physical) {
  if (!valid_robot_log(log)) return {};
  DuckEnv env(make_stand_task(), 1, game::kWalkerSubsteps);
  env.task().randomize = false;
  env.servo = servo;
  LogDelta d;
  if (physical && !env.set_physical_model(*physical)) return d;
  env.reset();
  if (!env.ready()) return d;
  f64 g = 0, gr = 0, q = 0, v = 0, qj[kActions] = {};
  for (std::size_t t = 0; t < log.action.size(); ++t) {
    if (!env.ready() || !finite_probe(env.probe())) return {};
    const f32* o = env.observation();  // what the simulated robot sees before tick t
    for (i32 i=0;i<kObs;++i) if (!std::isfinite(o[i])) return {};
    const std::vector<f32>& r = log.observation[t];
    for (i32 i = 0; i < 3; ++i) { const f64 e=static_cast<f64>(o[i])-r[i]; g+=e*e; }
    for (i32 i = 3; i < 6; ++i) { const f64 e=static_cast<f64>(o[i])-r[i]; gr+=e*e; }
    for (i32 j = 0; j < kActions; ++j) {
      const f64 e = static_cast<f64>(o[6 + j]) - r[static_cast<std::size_t>(6 + j)];
      q += e * e;
      qj[j] += e * e;
      const f64 ve=static_cast<f64>(o[20+j])-r[static_cast<std::size_t>(20+j)];
      v+=ve*ve;
    }
    env.step(log.action[t].data());
    ++d.ticks;
  }
  if (!env.ready() || !finite_probe(env.probe())) return {};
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
