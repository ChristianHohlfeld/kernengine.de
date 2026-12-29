// evaluate_jump (env.h): what a jump policy does in the Studio's physics.
#include <cmath>

#include "kern/lehrer/env.h"
#include "kern/lehrer/recipe.h"
#include "kern/core/dmath.h"
#include "kern/core/json.h"

namespace kern::lehrer {

void JumpMeter::tick(const game::GameWorld::WalkerProbe& p) {
  if (!started) { z0 = ground_z = p.position.z; started = true; }
  ++ticks;
  min_up = min_of(min_up, -p.gravity.z);
  const bool air = !p.foot_contact[0] && !p.foot_contact[1] && !p.body_contact;
  if (air) {
    if (!in_air) { liftoff_z = ground_z; flight = 0; }
    in_air = true;
    flight += kControlDt;
    longest = max_of(longest, flight);
    rise = max_of(rise, p.position.z - liftoff_z);
    air_apex = max_of(air_apex, p.position.z - z0);
  } else {
    in_air = false;
    ground_z = p.position.z;
  }
}

bool JumpMeter::finish(bool fell, const game::GameWorld::WalkerProbe& p, JumpReport& rep) const {
  const bool standing = !fell && p.foot_contact[0] && p.foot_contact[1] && !p.body_contact && p.gravity.z < -0.9f;
  const f32 tilt = kern::dm::acos(clamp(min_up, -1.0f, 1.0f)) * 57.2957795f;
  ++rep.episodes;
  rep.falls += fell ? 1 : 0;
  rep.height_mm += max_of(0.0f, air_apex) * 1000;
  rep.rise_mm += rise * 1000;
  rep.flight_s += longest;
  rep.tilt_deg += tilt;
  rep.best_height_mm = max_of(rep.best_height_mm, max_of(0.0f, air_apex) * 1000);
  rep.best_flight_s = max_of(rep.best_flight_s, longest);
  const bool real = standing && longest >= 0.06f - 1e-4f && rise >= 0.005f && tilt <= 30.0f;
  rep.jumps += real ? 1 : 0;
  return real;
}

void finish_report(JumpReport& rep) {
  if (!rep.episodes) return;
  const f32 n = static_cast<f32>(rep.episodes);
  rep.height_mm /= n;
  rep.rise_mm /= n;
  rep.flight_s /= n;
  rep.tilt_deg /= n;
}

JumpReport evaluate_jump(ActFn act, void* user, i32 episodes, u64 seed, i32 substeps, bool randomized) {
  JumpReport rep;
  for (i32 e = 0; e < episodes; ++e) {
    DuckEnv env(make_jump_task(), seed + static_cast<u64>(e) * 7919u, substeps > 0 ? substeps : game::kWalkerSubsteps);
    env.task().randomize = randomized;
    if (randomized) env.task().progress(100000);  // the curricula at their end: the full ranges
    env.reset();
    JumpMeter m;
    m.tick(env.probe());
    bool fell = false;
    for (;;) {
      f32 a[kActions];
      act(user, env.observation(), a);
      const Env::Step s = env.step(a);
      m.tick(env.probe());
      if (s.terminal) { fell = true; break; }
      if (s.timeout) break;
    }
    m.finish(fell, env.probe(), rep);
  }
  finish_report(rep);
  return rep;
}

// The ducks a walk is judged on: the recipe's own, the velstand recipe's starting upright without its
// toppling shoves. A fall is a fall over (tilted beyond 70 degrees, the velocity recipe's end), whether
// or not the task ends the episode there (velstand does not).
static std::unique_ptr<DuckEnv> walk_judge(const Recipe& recipe, u64 seed, i32 index) {
  if (recipe.task != "velstand") return make_env(recipe, seed, index);
  auto env = std::make_unique<DuckEnv>(make_velstand_task(true), seed * 1000003ull + static_cast<u64>(index), recipe.substeps);
  env->servo = recipe.servo;
  return env;
}
static bool fallen_over(const game::GameWorld::WalkerProbe& p) { return p.gravity.z > -kern::dm::cos(70.0f * 0.0174532925f); }

bool stands_still(const WalkTrial& t) { return !t.fell && t.drift <= kStandDrift && std::fabs(t.rate) <= kStandTurn; }

WalkReport evaluate_walking(ActFn act, void* user, const Recipe& recipe, f32 seconds) {
  WalkReport rep;
  WalkTrial* trials[3] = {&rep.stand, &rep.forward, &rep.turn};
  const f32 commands[3][3] = {{0, 0, 0}, {kWalkForward, 0, 0}, {0, 0, kWalkTurn}};
  constexpr f32 kSettle = 2.0f;  // s: the first steps are not the gait
  for (i32 k = 0; k < 3; ++k) {
    WalkTrial& t = *trials[k];
    for (i32 i = 0; i < 3; ++i) t.command[i] = commands[k][i];
    std::unique_ptr<DuckEnv> env = walk_judge(recipe, 3000, k);
    if (!env || !env->task().hold_command(commands[k])) return rep;
    env->task().randomize = false;
    env->reset();
    auto yaw_of = [](const Quat& q) { return kern::dm::atan2(2.0f * (q.w * q.z + q.x * q.y), 1.0f - 2.0f * (q.y * q.y + q.z * q.z)); };
    const i32 ticks = static_cast<i32>(std::lround(seconds / kControlDt)), settle = static_cast<i32>(std::lround(kSettle / kControlDt));
    const f32 heading = yaw_of(env->probe().rotation);
    const Vec3 ahead = {kern::dm::cos(heading), kern::dm::sin(heading), 0};
    Vec3 from = env->probe().position;
    f32 yaw = 0, last = heading, from_yaw = 0;
    bool contact[2] = {env->probe().foot_contact[0], env->probe().foot_contact[1]};
    i32 touchdowns = 0, held = 0;
    for (i32 step = 1; step <= ticks; ++step) {
      f32 a[kActions];
      act(user, env->observation(), a);
      const Env::Step s = env->step(a);
      const auto& p = env->probe();
      f32 y = yaw_of(p.rotation), d = y - last;
      if (d > 3.14159265f) d -= 6.2831853f;
      if (d < -3.14159265f) d += 6.2831853f;
      yaw += d;
      last = y;
      if (step == settle) { from = p.position; from_yaw = yaw; }
      if (step > settle) {
        for (i32 f = 0; f < 2; ++f) touchdowns += p.foot_contact[f] && !contact[f];
        ++held;
        const f32 time = static_cast<f32>(held) * kControlDt;
        t.speed = ((p.position.x - from.x) * ahead.x + (p.position.y - from.y) * ahead.y) / time;
        t.drift = kern::dm::hypot(p.position.x - from.x, p.position.y - from.y) / time;
        t.rate = (yaw - from_yaw) / time;
        t.touchdowns = static_cast<f32>(touchdowns) / time;
      }
      for (i32 f = 0; f < 2; ++f) contact[f] = p.foot_contact[f];
      t.self_contact_ticks += p.self_contact || p.part_contact;
      t.seconds = static_cast<f32>(step) * kControlDt;
      if (s.terminal || fallen_over(p)) { t.fell = true; break; }
      if (s.timeout) break;
    }
  }
  return rep;
}

WalkSweep evaluate_walking_randomised(ActFn act, void* user, const Recipe& recipe, i32 episodes, u64 seed, f32 seconds) {
  WalkSweep r;
  f64 speed_error = 0, rate_error = 0, speed_cmd = 0, rate_cmd = 0;
  i64 samples = 0;
  const i32 ticks = static_cast<i32>(std::lround(seconds / kControlDt)), settle = static_cast<i32>(std::lround(2.0f / kControlDt));
  for (i32 e = 0; e < episodes; ++e) {
    std::unique_ptr<DuckEnv> env = walk_judge(recipe, seed, e);
    if (!env) return r;
    prepare_env(*env, recipe, 1 << 20);  // (every curriculum at its end: full randomisation and pushes)
    env->task().randomize = true;
    env->reset();
    ++r.episodes;
    std::vector<std::pair<i32, bool>> touched;  // (tick, upright) of each self-contact tick
    i32 last_step = 0;
    bool fell = false;
    for (i32 step = 1; step <= ticks; ++step) {
      const f32* o = env->observation();
      const f32 command[3] = {o[48], o[49], o[50]};
      f32 a[kActions];
      act(user, o, a);
      const Env::Step s = env->step(a);
      const auto& p = env->probe();
      r.self_contact_ticks += p.self_contact || p.part_contact;
      if (p.self_contact || p.part_contact) touched.push_back({step, p.gravity.z < -0.906f});  // (cos 25 degrees)
      last_step = step;
      r.seconds += kControlDt;
      if (step > settle) {
        const Quat& q = p.rotation;
        const f32 yaw = kern::dm::atan2(2.0f * (q.w * q.z + q.x * q.y), 1.0f - 2.0f * (q.y * q.y + q.z * q.z));
        const f32 c = kern::dm::cos(yaw), sn = kern::dm::sin(yaw);
        const f32 vx = c * p.velocity.x + sn * p.velocity.y, vy = -sn * p.velocity.x + c * p.velocity.y;
        speed_error += std::sqrt((vx - command[0]) * (vx - command[0]) + (vy - command[1]) * (vy - command[1]));
        rate_error += std::fabs(p.spin.z - command[2]);
        speed_cmd += std::sqrt(command[0] * command[0] + command[1] * command[1]);
        rate_cmd += std::fabs(command[2]);
        ++samples;
      }
      if (s.terminal || fallen_over(p)) { ++r.falls; fell = true; break; }
      if (s.timeout) break;
    }
    const i32 last_second = static_cast<i32>(std::lround(1.0f / kControlDt));
    for (const auto& [t, upright] : touched) {
      if (fell && t > last_step - last_second) ++r.self_contact_falling;
      else if (upright) ++r.self_contact_upright;
    }
  }
  if (samples > 0) {
    r.speed_error = static_cast<f32>(speed_error / static_cast<f64>(samples));
    r.rate_error = static_cast<f32>(rate_error / static_cast<f64>(samples));
    r.speed_commanded = static_cast<f32>(speed_cmd / static_cast<f64>(samples));
    r.rate_commanded = static_cast<f32>(rate_cmd / static_cast<f64>(samples));
  }
  return r;
}

std::string walk_report_json(const WalkReport& r) {
  auto trial = [](const WalkTrial& t) {
    json::Value v = json::Value::object();
    json::Value c = json::Value::array();
    for (f32 x : t.command) c.push(static_cast<f64>(x));
    v.set("command", c);
    v.set("speed", static_cast<f64>(t.speed));
    v.set("drift", static_cast<f64>(t.drift));
    v.set("rate", static_cast<f64>(t.rate));
    v.set("touchdowns", static_cast<f64>(t.touchdowns));
    v.set("seconds", static_cast<f64>(t.seconds));
    v.set("fell", t.fell);
    return v;
  };
  json::Value v = json::Value::object();
  v.set("stand", trial(r.stand));
  v.set("forward", trial(r.forward));
  v.set("turn", trial(r.turn));
  v.set("falls", r.falls());
  return json::stringify(v);
}

const char* standup_start_name(i32 start) {
  static const char* names[kStandupStarts] = {"front", "back", "sitting", "standing", "side"};
  return start >= 0 && start < kStandupStarts ? names[start] : "";
}

namespace {
// One stand-up episode to its end: is the duck up at the end, since when, how it got there.
StandupTrial standup_episode(DuckEnv& env, ActFn act, void* user) {
  StandupTrial t;
  i32 since = -1, step = 0;
  bool been_up = false;
  for (;;) {
    f32 a[kActions];
    act(user, env.observation(), a);
    const Env::Step s = env.step(a);
    ++step;
    const auto& p = env.probe();
    t.height = p.position.z;
    t.tilt = kern::dm::acos(clamp(-p.gravity.z, -1.0f, 1.0f)) * (180.0f / 3.14159265f);
    t.peak_spin = max_of(t.peak_spin, std::sqrt(p.spin.x * p.spin.x + p.spin.y * p.spin.y + p.spin.z * p.spin.z));
    const bool up = t.height >= kUpHeight && t.tilt <= kUpTilt;
    if (!up) since = -1;
    else if (since < 0) since = step;
    been_up = been_up || up;
    if (game::GameWorld::WalkerGroundForces f; been_up && !t.struck && env.world().walker_ground_forces(env.duck(), f))
      t.struck = f.head.x != 0 || f.head.y != 0 || f.head.z != 0;
    if (s.terminal || s.timeout) break;
  }
  const i32 last_second = static_cast<i32>(std::lround(1.0f / kControlDt));
  t.up = since >= 0 && step - since + 1 >= last_second;
  t.seconds = t.up ? static_cast<f32>(since) * kControlDt : 0.0f;
  return t;
}
}  // namespace

// The robot a recipe's stand-up is judged on: the one it trained on - the stand-up recipe's (Pollen's
// robot_groundcontact.xml, on which Pollen's scene.xml tries it too), or the velstand recipe's own (every
// part collides, gear play).
static std::unique_ptr<Task> standup_judge(const Recipe& recipe, i32 start) {
  const bool velstand = recipe.task == "velstand";
  return make_standup_task(start, true, velstand ? game::DuckCollisions::all : game::DuckCollisions::standup, velstand);
}

StandupReport evaluate_standup(ActFn act, void* user, const Recipe& recipe) {
  StandupReport rep;
  for (i32 k = 0; k < kStandupStarts; ++k) {
    DuckEnv env(standup_judge(recipe, k), 3000 * 1000003ull + static_cast<u64>(k), recipe.substeps);
    env.servo = recipe.servo;
    env.task().progress(1 << 20);  // (the commands' and the rewards' final stage)
    env.task().randomize = false;
    env.reset();
    rep.trial[k] = standup_episode(env, act, user);
  }
  return rep;
}

StandupSweep evaluate_standup_randomised(ActFn act, void* user, const Recipe& recipe, i32 episodes, u64 seed) {
  StandupSweep r;
  for (i32 e = 0; e < episodes; ++e) {
    auto env = std::make_unique<DuckEnv>(standup_judge(recipe, -1), seed * 1000003ull + static_cast<u64>(e), recipe.substeps);
    env->servo = recipe.servo;
    prepare_env(*env, recipe, 1 << 20);  // (every curriculum at its end: full randomisation, pushes, the final mix of starts)
    env->task().randomize = true;
    env->reset();
    // What it started as, read from the start itself: upright and high (standing), upright and low
    // (sitting), nose down (front), else on its back.
    const auto& p = env->probe();
    const i32 kind = p.gravity.z < -0.9f ? (p.position.z > 0.10f ? 3 : 2) : p.gravity.x > 0.7f ? 0 : 1;
    const StandupTrial t = standup_episode(*env, act, user);
    ++r.episodes;
    ++r.started[kind];
    r.up += t.up;
    r.struck += t.struck;
    r.got_up[kind] += t.up;
  }
  return r;
}

std::string standup_report_json(const StandupReport& r) {
  json::Value v = json::Value::object();
  for (i32 k = 0; k < kStandupStarts; ++k) {
    const StandupTrial& t = r.trial[k];
    json::Value x = json::Value::object();
    x.set("up", t.up);
    x.set("seconds", static_cast<f64>(t.seconds));
    x.set("height", static_cast<f64>(t.height));
    x.set("tilt", static_cast<f64>(t.tilt));
    x.set("peakSpin", static_cast<f64>(t.peak_spin));
    x.set("struck", t.struck);
    v.set(standup_start_name(k), x);
  }
  v.set("up", static_cast<f64>(r.up()));
  return json::stringify(v);
}

std::string evaluate_training(const Recipe& recipe, Ppo& learner, i32 episodes) {
  if (recipe.task == "standup") {
    (void)episodes;
    return standup_report_json(evaluate_standup([](void* u, const f32* o, f32* a) { static_cast<Ppo*>(u)->act(o, a); }, &learner, recipe));
  }
  if (recipe.task == "velocity") {
    (void)episodes;
    return walk_report_json(evaluate_walking([](void* u, const f32* o, f32* a) { static_cast<Ppo*>(u)->act(o, a); }, &learner, recipe));
  }
  if (recipe.task.compare(0, 7, "motion:") == 0) {
    const i32 n = clamp(episodes, 1, 16);
    f64 error2 = 0, samples = 0;
    i32 falls = 0;
    for (i32 run = 0; run < n; ++run) {
      std::unique_ptr<DuckEnv> env = make_env(recipe, 2000, run);
      env->task().randomize = false;
      env->reset();
      const i32 max_ticks = static_cast<i32>(env->task().episode_seconds() / kControlDt);
      for (i32 t = 0; t < max_ticks; ++t) {
        f32 a[kActions] = {}, expected[kActions] = {};
        learner.act(env->observation(), a);
        const Env::Step state = env->step(a);
        env->task().reference_action(env->steps(), expected);
        for (i32 j = 0; j < kActions; ++j) {
          const f64 d = env->probe().joint[j] - expected[j];
          error2 += d * d;
        }
        ++samples;
        if (state.terminal) { ++falls; break; }
        if (state.timeout) break;
      }
    }
    json::Value v = json::Value::object();
    v.set("episodes", n);
    v.set("falls", falls);
    v.set("meanErrorDeg", samples > 0 ? std::sqrt(error2 / (samples * kActions)) * 57.2957795 : 0.0);
    return json::stringify(v);
  }
  if (recipe.task.compare(0, 9, "scenario:") == 0) {
    const i32 n = clamp(episodes, 1, 32);
    i32 success = 0, falls = 0;
    f64 total = 0;
    for (i32 k = 0; k < n; ++k) {
      std::unique_ptr<DuckEnv> env = make_env(recipe, 2000, k);
      if (!env) return {};
      env->task().randomize = false;
      env->reset();
      for (i32 step = 0; step < 3000; ++step) {
        f32 action[kActions] = {};
        learner.act(env->observation(), action);
        const Env::Step result = env->step(action);
        if (result.terminal || result.timeout) break;
      }
      total += env->episode_return();
      if (env->task().succeeded()) ++success;
      else ++falls;
    }
    json::Value v = json::Value::object();
    v.set("episodes", n);
    v.set("successes", success);
    v.set("failures", falls);
    v.set("meanReturn", total / n);
    return json::stringify(v);
  }
  if (recipe.task != "jump") return {};
  const JumpReport r = evaluate_jump([](void* u, const f32* o, f32* a) { static_cast<Ppo*>(u)->act(o, a); }, &learner, max_of(1, episodes), 1000,
                                     recipe.substeps);
  json::Value v = json::Value::object();
  v.set("jumps", r.jumps);
  v.set("episodes", r.episodes);
  v.set("heightMm", static_cast<f64>(r.height_mm));
  v.set("riseMm", static_cast<f64>(r.rise_mm));
  v.set("tiltDeg", static_cast<f64>(r.tilt_deg));
  v.set("flightS", static_cast<f64>(r.flight_s));
  v.set("falls", r.falls);
  return json::stringify(v);
}


}  // namespace kern::lehrer
