// Self-calibration of joint zeros and the IMU's mounting (nullpunkte.h, docs/selbstkalibrierung.md).
#include "kern/lehrer/nullpunkte.h"

#include <cmath>
#include <cstring>

#include "kern/lehrer/cmaes.h"

namespace kern::lehrer {

namespace {
// The ways of lying the moves start from (make_standup_task's families): on its back, on its front, sitting, on
// its side - four attitudes of the trunk, so the IMU's mounting shows about every axis.
constexpr i32 kStartFamily[kZeroStarts] = {1, 0, 2, 4};
constexpr i32 kReach = 15;        // ticks to a pose; the rest of kZeroPoseTicks it is held
constexpr i32 kCompared = 8;      // the last ticks of a hold are compared: the body has come to rest
constexpr f32 kSwing = 0.7f;      // rad a pose may lie from home (legs), 0.5 of it for the head
constexpr i32 kLaidDown = 40;     // ticks a laid-down duck's joints move to where they happen to stand

/// A fixed sequence of numbers in -1..1 (the same on every machine: no library's random generator).
f32 fixed(u32 start, u32 pose, u32 joint) {
  u32 x = start * 0x9E3779B9u + pose * 0x85EBCA6Bu + joint * 0xC2B2AE35u + 0x27D4EB2Fu;
  x ^= x >> 15; x *= 0x2C1B3C6Du; x ^= x >> 12; x *= 0x297A2D39u; x ^= x >> 15;
  return static_cast<f32>(x >> 8) / 8388608.0f - 1.0f;
}

Quat from_rotation_vector(const f32 v[3]) {
  const f32 angle = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
  if (angle < 1e-9f) return Quat{};
  const f32 s = std::sin(0.5f * angle) / angle;
  return Quat{v[0] * s, v[1] * s, v[2] * s, std::cos(0.5f * angle)};
}
}  // namespace

void zero_run_goal(i32 start, i32 tick, const f32 began[kActions], f32 goal[kActions]) {
  const i32 pose = min_of(tick / kZeroPoseTicks, kZeroPoses - 1), into = tick - pose * kZeroPoseTicks;
  const f32 u = min_of(1.0f, static_cast<f32>(into + 1) / kReach), blend = 0.5f - 0.5f * std::cos(3.14159265f * u);
  auto pose_of = [&](i32 k, i32 j) { return (j >= 5 && j < 9 ? 0.5f * kSwing : kSwing) * fixed(static_cast<u32>(start), static_cast<u32>(k), static_cast<u32>(j)); };
  for (i32 j = 0; j < kActions; ++j) {
    const f32 from = pose == 0 ? began[j] : pose_of(pose - 1, j), to = pose_of(pose, j);
    goal[j] = from + (to - from) * blend;
  }
}

ZeroRecording simulate_zero_run(const ZeroError& e, const game::ServoProfile& servo, u64 as_laid_down) {
  ZeroRecording rec;
  rec.gravity.reserve(kZeroStarts * kZeroTicks);
  rec.joint.reserve(kZeroStarts * kZeroTicks);
  const Quat mount = from_rotation_vector(e.mount);
  const Quat to_imu{-mount.x, -mount.y, -mount.z, mount.w};
  Rng chance(as_laid_down ? as_laid_down : 1);
  const Task::Noise sensor;   // (the sensors' noise as the trainings have it)
  for (i32 s = 0; s < kZeroStarts; ++s) {
    DuckEnv env(make_standup_task(kStartFamily[s], true, game::DuckCollisions::scene), 1, game::kWalkerSubsteps);
    env.task().randomize = false;
    env.servo = servo;
    env.reset();
    if (as_laid_down) {
      // somebody laid it down: its joints stand where they happen to (up to 0.4 rad from the model's way of lying)
      f32 somewhere[kActions];
      for (i32 j = 0; j < kActions; ++j) somewhere[j] = env.observation()[6 + j] + chance.uniform(-0.4f, 0.4f);
      for (i32 t = 0; t < kLaidDown; ++t) env.step(somewhere);
    }
    // where the joints stand as the run begins, as this duck reports them
    f32 began[kActions];
    for (i32 j = 0; j < kActions; ++j) began[j] = env.observation()[6 + j] + e.joint[j];
    for (i32 t = 0; t < kZeroTicks; ++t) {
      f32 goal[kActions], action[kActions];
      zero_run_goal(s, t, began, goal);
      for (i32 j = 0; j < kActions; ++j) action[j] = goal[j] - e.joint[j];   // (a joint goes to its goal less its error)
      env.step(action);
      const f32* o = env.observation();
      const Vec3 g = to_imu.rotate({o[3], o[4], o[5]});
      std::array<f32, 3> gravity = {g.x, g.y, g.z};
      std::array<f32, kActions> joint;
      for (i32 j = 0; j < kActions; ++j) joint[static_cast<std::size_t>(j)] = o[6 + j] + e.joint[j];
      if (as_laid_down) {
        for (f32& v : gravity) v += chance.uniform(-sensor.gravity, sensor.gravity);
        for (f32& v : joint) v += chance.uniform(-sensor.joint_pos, sensor.joint_pos);
      }
      rec.gravity.push_back(gravity);
      rec.joint.push_back(joint);
    }
  }
  return rec;
}

f64 zero_recording_distance(const ZeroRecording& a, const ZeroRecording& b) {
  const std::size_t n = min_of(a.gravity.size(), b.gravity.size());
  f64 sum = 0;
  i64 count = 0;
  for (std::size_t t = 0; t < n; ++t) {
    if (static_cast<i32>(t % kZeroPoseTicks) < kZeroPoseTicks - kCompared) continue;
    for (std::size_t i = 0; i < 3; ++i) { const f64 d = a.gravity[t][i] - b.gravity[t][i]; sum += d * d; }
    for (std::size_t j = 0; j < static_cast<std::size_t>(kActions); ++j) { const f64 d = a.joint[t][j] - b.joint[t][j]; sum += 0.25 * d * d; }
    ++count;
  }
  return count ? sum / static_cast<f64>(count) : 0;
}

ZeroFit fit_zero_error(const ZeroRecording& recorded, const game::ServoProfile& servo, const ParallelFor& run, i32 generations, u64 seed) {
  // the search's coordinates: the 14 joints' errors and the mount's three, in units of 0.1 rad (5.7 deg)
  constexpr f64 kUnit = 0.1;
  auto from_x = [&](const std::vector<f64>& x) {
    ZeroError e;
    for (i32 j = 0; j < kActions; ++j) e.joint[j] = static_cast<f32>(x[static_cast<std::size_t>(j)] * kUnit);
    for (i32 i = 0; i < 3; ++i) e.mount[i] = static_cast<f32>(x[static_cast<std::size_t>(kActions + i)] * kUnit);
    return e;
  };
  ZeroFit fit;
  const std::vector<f64> start(static_cast<std::size_t>(kActions + 3), 0.0);
  fit.distance_uncalibrated = zero_recording_distance(simulate_zero_run(ZeroError{}, servo), recorded);
  const CmaesResult r = cmaes_minimise(start, 1.0, generations, seed, [&](const std::vector<std::vector<f64>>& xs, std::vector<f64>& costs) {
    costs.assign(xs.size(), 0.0);
    run(static_cast<i32>(xs.size()), [&](i32 i) { costs[static_cast<std::size_t>(i)] = zero_recording_distance(simulate_zero_run(from_x(xs[static_cast<std::size_t>(i)]), servo), recorded); });
  });
  fit.found = from_x(r.best);
  fit.distance = r.best_cost;
  fit.evaluations = r.evaluations;
  return fit;
}

}  // namespace kern::lehrer
