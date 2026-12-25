// The self-calibration on the simulated duck (nullpunkte.h, docs/selbstkalibrierung.md).
#include "kern/lehrer/nullpunkte.h"


namespace kern::lehrer {

namespace {
constexpr i32 kOnItsBack = 1;   // make_standup_task's family
void prepare(DuckEnv& env, const game::ServoProfile& servo) {
  env.task().randomize = false;
  env.servo = servo;
  env.reset();
}
f32 home(i32 j) { return game::micro_duck_joint(j).home; }
}  // namespace

namespace {
// (how far this duck's parts are from Pollen's, deg)
f32 parts_off[kActions][2];
void end_at_the_parts(game::Level& l, game::ActorId duck) {
  // (the duck's hinges in the model's order: the links after the trunk)
  i32 j = 0;
  for (game::Actor& a : l.actors)
    for (game::JointComponent& c : a.joints)
      if (c.servo && c.kind == game::JointKind::hinge && c.armature > 0 && j < kActions) {
        c.lower = robot::kPartsLow[j] * 57.29577951f + parts_off[j][0];
        c.upper = robot::kPartsHigh[j] * 57.29577951f + parts_off[j][1];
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

}  // namespace kern::lehrer
