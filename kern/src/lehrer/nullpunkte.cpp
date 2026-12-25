// The self-calibration on the simulated duck (nullpunkte.h, docs/selbstkalibrierung.md).
#include "kern/lehrer/nullpunkte.h"


namespace kern::lehrer {

namespace {
constexpr i32 kOnItsBack = 1, kStanding = 3;   // make_standup_task's families
void prepare(DuckEnv& env, const game::ServoProfile& servo) {
  env.task().randomize = false;
  env.servo = servo;
  env.reset();
}
f32 home(i32 j) { return game::micro_duck_joint(j).home; }
}  // namespace

robot::StopProbe simulate_stops(const ZeroError& e, const game::ServoProfile& servo, const robot::StopTable& table, const bool probed[kActions], u64 as_laid_down, f32* seconds) {
  DuckEnv env(make_standup_task(kOnItsBack, true, game::DuckCollisions::scene), 1, game::kWalkerSubsteps);
  prepare(env, servo);
  Rng chance(as_laid_down ? as_laid_down : 1);
  const Task::Noise sensor;
  if (as_laid_down) {
    f32 somewhere[kActions];
    for (i32 j = 0; j < kActions; ++j) somewhere[j] = env.observation()[6 + j] + chance.uniform(-0.4f, 0.4f);
    for (i32 t = 0; t < 40; ++t) env.step(somewhere);
  }
  f32 reported[robot::kProbeJoints] = {}, goal[robot::kProbeJoints], action[kActions];   // (the beak: not in this simulation)
  auto read = [&] {
    for (i32 j = 0; j < kActions; ++j)
      reported[j] = env.observation()[6 + j] + home(j) + e.joint[j] + (as_laid_down ? chance.uniform(-sensor.joint_pos, sensor.joint_pos) : 0.0f);
  };
  robot::StopProbe probe;
  read();
  bool with_beak[robot::kProbeJoints] = {};
  for (i32 j = 0; j < kActions; ++j) with_beak[j] = probed[j];
  probe.begin(reported, with_beak, table);
  i32 ticks = 0;
  for (; ticks < 50 * 600; ++ticks) {
    const bool on = probe.tick(reported, goal);
    if (!on) break;
    for (i32 j = 0; j < kActions; ++j) action[j] = goal[j] - e.joint[j] - home(j);
    env.step(action);
    read();
  }
  if (seconds) *seconds = static_cast<f32>(ticks) / 50.0f;
  return probe;
}

void simulate_gravity(bool standing, const ZeroError& e, const game::ServoProfile& servo, u64 noise, f64 gravity[3]) {
  constexpr i32 kTicks = 150, kRead = 25;
  DuckEnv env(make_standup_task(standing ? kStanding : kOnItsBack, true, game::DuckCollisions::scene), 1, game::kWalkerSubsteps);
  prepare(env, servo);
  Rng chance(noise ? noise : 1);
  const Task::Noise sensor;
  const Quat to_imu{-e.mount.x, -e.mount.y, -e.mount.z, e.mount.w};
  f32 action[kActions];
  for (i32 j = 0; j < kActions; ++j) action[j] = (standing ? 0.0f : env.observation()[6 + j]) - e.joint[j];
  for (i32 i = 0; i < 3; ++i) gravity[i] = 0;
  for (i32 t = 0; t < kTicks; ++t) {
    env.step(action);
    if (t < kTicks - kRead) continue;
    const Vec3 g = to_imu.rotate({env.observation()[3], env.observation()[4], env.observation()[5]});
    const f32 v[3] = {g.x, g.y, g.z};
    for (i32 i = 0; i < 3; ++i) gravity[i] += (v[i] + (noise ? chance.uniform(-sensor.gravity, sensor.gravity) : 0.0f)) / kRead;
  }
}

robot::StopTable make_stop_table(const game::ServoProfile& servo) {
  robot::StopTable t{};
  {
    DuckEnv env(make_standup_task(kOnItsBack, true, game::DuckCollisions::scene), 1, game::kWalkerSubsteps);
    prepare(env, servo);
    for (i32 j = 0; j < kActions; ++j) {
      t.rest[j] = env.observation()[6 + j] + home(j);
      t.low[j] = game::micro_duck_joint(j).lower;
      t.high[j] = game::micro_duck_joint(j).upper;
    }
  }
  // the beak hangs on the head alone, nothing but its own stops ends its travel; a joint gives about as much at them
  // as the others do (measured on those: 0.004 rad)
  const game::MicroDuckJoint beak = game::micro_duck_joint(robot::kProbeBeak);
  t.low[robot::kProbeBeak] = beak.lower - 0.004f;
  t.high[robot::kProbeBeak] = beak.upper + 0.004f;
  t.rest[robot::kProbeBeak] = beak.home;
  bool all[kActions];
  for (bool& b : all) b = true;
  // (its zeros are right: what the probe finds is where the ends are. A second time from the ends found, so the
  // joints rest between the probes as they will on a duck.)
  for (i32 round = 0; round < 2; ++round) {
    const robot::StopProbe p = simulate_stops(ZeroError{}, servo, t, all);
    for (i32 j = 0; j < kActions; ++j) if (p.result(j) != robot::StopProbe::Result::no_end) { t.low[j] = p.low(j); t.high[j] = p.high(j); }
  }
  f64 g[3];
  simulate_gravity(false, ZeroError{}, servo, 0, g);
  for (i32 i = 0; i < 3; ++i) t.gravity_back[i] = static_cast<f32>(g[i]);
  simulate_gravity(true, ZeroError{}, servo, 0, g);
  for (i32 i = 0; i < 3; ++i) t.gravity_standing[i] = static_cast<f32>(g[i]);
  return t;
}

}  // namespace kern::lehrer
