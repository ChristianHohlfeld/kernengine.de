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

namespace {
// Where the parts end each joint (degrees; tools/referenz/anschlaege.py, those that do not hang on another joint).
// The head's turn: nowhere - here as far as a hinge goes. The hips' swing: where the bent leg meets the hip and the trunk,
// with the leg as the probe bends it for that (a hinge here knows no other joint).
constexpr f32 kPartsLow[kActions] = {-23.75f, -23.5f, -24.5f, -110.25f, -79.25f, -140, -89.75f, -175, -25, -80, -25.75f, -82, -91, -73.5f};
constexpr f32 kPartsHigh[kActions] = {80, 25.75f, 82, 91, 73.5f, 66.75f, 96, 175, 25, 23.75f, 23.5f, 24.5f, 110.25f, 79.25f};
f32 parts_off[kActions][2];
void end_at_the_parts(game::Level& l, game::ActorId duck) {
  // (the duck's hinges in the model's order: the links after the trunk)
  i32 j = 0;
  for (game::Actor& a : l.actors)
    for (game::JointComponent& c : a.joints)
      if (c.servo && c.kind == game::JointKind::hinge && c.armature > 0 && j < kActions) {
        c.lower = kPartsLow[j] + parts_off[j][0];
        c.upper = kPartsHigh[j] + parts_off[j][1];
        ++j;
      }
}
}  // namespace

robot::EndProbe simulate_ends(const ZeroError& e, const game::ServoProfile& servo, const f32 known[kActions], const f32 within[kActions], f32 geometry, u64 seed,
                              f32* seconds, f32* furthest) {
  Rng chance(seed ? seed : 1);
  for (auto& both : parts_off) for (f32& off : both) off = chance.uniform(-geometry, geometry) * 57.29577951f;
  DuckEnv env(make_standup_task(kOnItsBack, true, game::DuckCollisions::scene), 1, game::kWalkerSubsteps);
  env.rebuild = end_at_the_parts;
  prepare(env, servo);
  const Task::Noise sensor;
  f32 somewhere[kActions];
  for (i32 j = 0; j < kActions; ++j) somewhere[j] = env.observation()[6 + j] + chance.uniform(-0.4f, 0.4f);
  for (i32 t = 0; t < 40; ++t) env.step(somewhere);
  f32 reported[robot::kEndJoints], goal[robot::kEndJoints], action[kActions];
  if (furthest) *furthest = -1e9f;
  auto read = [&] {
    for (i32 j = 0; j < kActions; ++j) {
      const f32 at = env.observation()[6 + j] + home(j);
      reported[j] = at + e.joint[j] + chance.uniform(-sensor.joint_pos, sensor.joint_pos);
      if (furthest) *furthest = max_of(*furthest, max_of(game::micro_duck_joint(j).lower - at, at - game::micro_duck_joint(j).upper));
    }
  };
  read();
  robot::EndProbe probe;
  probe.begin(reported, known, within);
  i32 ticks = 0;
  for (; ticks < 50 * 600 && probe.tick(reported, goal); ++ticks) {
    for (i32 j = 0; j < kActions; ++j) action[j] = goal[j] - e.joint[j] - home(j);
    env.step(action);
    read();
  }
  if (seconds) *seconds = static_cast<f32>(ticks) / 50.0f;
  return probe;
}

void simulate_standing_hips(const ZeroError& e, const game::ServoProfile& servo, u64 seed, f32 hips[2]) {
  DuckEnv env(make_standup_task(kStanding, true, game::DuckCollisions::scene), 1, game::kWalkerSubsteps);
  prepare(env, servo);
  Rng chance(seed ? seed : 1);
  const Task::Noise sensor;
  f32 action[kActions];
  for (i32 j = 0; j < kActions; ++j) action[j] = -e.joint[j];
  hips[0] = hips[1] = 0;
  for (i32 t = 0; t < 150; ++t) {
    env.step(action);
    if (t < 125) continue;
    const f64 g[3] = {env.observation()[3], env.observation()[4], env.observation()[5]};
    f32 q[kActions];   // (hip as reported, knee and ankle by what was found of them: their error is what is left)
    for (i32 j = 0; j < kActions; ++j) q[j] = env.observation()[6 + j] + home(j) + e.joint[j] + chance.uniform(-sensor.joint_pos, sensor.joint_pos);
    hips[0] += robot::hip_from_standing(true, q[2], q[3], q[4], g) / 25;
    hips[1] += robot::hip_from_standing(false, q[11], q[12], q[13], g) / 25;
  }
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
