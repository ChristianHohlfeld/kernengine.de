// Self-calibration of joint zeros and the IMU's mounting (nullpunkte.h, docs/selbstkalibrierung.md).
#include "kern/lehrer/nullpunkte.h"

#include <cmath>
#include <cstring>
#include <utility>


namespace kern::lehrer {

namespace {
// The ways of lying the moves start from (make_standup_task's families): on its back and on its front. Measured
// (kern_lehrer --nullpunkte-studie --generationen 0, six ducks): from these two the moves repeat whatever way the
// duck was laid down (distance with the true errors 0.001-0.007); sitting, it tipped over in two of six (1.4-1.6).
constexpr i32 kStartFamily[kZeroStarts] = {1, 0};
constexpr i32 kToRest = 50;       // ticks to the model's way of lying; the rest of kZeroSettle the duck rests
constexpr i32 kOut = 20, kHeld = 20, kBack = 15;   // a probe: out, held, back (the rest of kZeroProbeTicks at rest)
constexpr i32 kCompared = 8;      // the last ticks of a probe's hold are compared: the body has come to rest
constexpr f32 kProbe = 0.5f;      // rad a probed joint leaves the rest (legs), half of it for the head
constexpr i32 kLaidDown = 40;     // ticks a laid-down duck's joints move to where they happen to stand

Quat from_rotation_vector(const f32 v[3]) {
  const f32 angle = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
  if (angle < 1e-9f) return Quat{};
  const f32 s = std::sin(0.5f * angle) / angle;
  return Quat{v[0] * s, v[1] * s, v[2] * s, std::cos(0.5f * angle)};
}
}  // namespace

void zero_run_goal(i32 start, i32 tick, const f32 began[kActions], const f32 rest[kActions], f32 goal[kActions]) {
  auto ease = [](f32 u) { u = clamp(u, 0.0f, 1.0f); return 0.5f - 0.5f * std::cos(3.14159265f * u); };
  if (tick < kZeroSettle) {
    const f32 blend = ease(static_cast<f32>(tick + 1) / kToRest);
    for (i32 j = 0; j < kActions; ++j) goal[j] = began[j] + (rest[j] - began[j]) * blend;
    return;
  }
  const i32 probe = min_of((tick - kZeroSettle) / kZeroProbeTicks, kActions - 1), into = tick - kZeroSettle - probe * kZeroProbeTicks;
  for (i32 j = 0; j < kActions; ++j) goal[j] = rest[j];
  // (which way a joint leaves the rest alternates with the joint and the start: over the three starts each joint
  // is probed both ways)
  const f32 way = ((probe + start) & 1) ? -1.0f : 1.0f, far = way * (probe >= 5 && probe < 9 ? 0.5f * kProbe : kProbe);
  const f32 out = into < kOut ? ease(static_cast<f32>(into + 1) / kOut) : into < kOut + kHeld ? 1.0f : 1.0f - ease(static_cast<f32>(into - kOut - kHeld + 1) / kBack);
  goal[probe] = rest[probe] + far * out;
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
    // the model's way of lying for this start: where its joints stand as its episode begins
    f32 rest[kActions];
    for (i32 j = 0; j < kActions; ++j) rest[j] = env.observation()[6 + j];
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
      zero_run_goal(s, t, began, rest, goal);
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
    // (the held ticks of each probe, and the rest before the first)
    const i32 in_run = static_cast<i32>(t % kZeroTicks), into = in_run < kZeroSettle ? in_run - (kZeroSettle - kOut - kHeld) : (in_run - kZeroSettle) % kZeroProbeTicks;
    if (into < kOut + kHeld - kCompared || into >= kOut + kHeld) continue;
    for (std::size_t i = 0; i < 3; ++i) { const f64 d = a.gravity[t][i] - b.gravity[t][i]; sum += d * d; }
    for (std::size_t j = 0; j < static_cast<std::size_t>(kActions); ++j) { const f64 d = a.joint[t][j] - b.joint[t][j]; sum += 0.25 * d * d; }
    ++count;
  }
  return count ? sum / static_cast<f64>(count) : 0;
}

namespace {
constexpr i32 kUnknowns = kActions + 3;
constexpr f64 kJointWeight = 0.5;   // a joint's reading against gravity's components (as zero_recording_distance)

ZeroError error_of(const std::vector<f64>& x) {
  ZeroError e;
  for (i32 j = 0; j < kActions; ++j) e.joint[j] = static_cast<f32>(x[static_cast<std::size_t>(j)]);
  for (i32 i = 0; i < 3; ++i) e.mount[i] = static_cast<f32>(x[static_cast<std::size_t>(kActions + i)]);
  return e;
}

/// What a recording says, hold by hold: per start the rest and each probe, the mean over its last held ticks.
std::vector<f64> holds_of(const ZeroRecording& r) {
  std::vector<f64> out;
  for (std::size_t s = 0; (s + 1) * kZeroTicks <= r.gravity.size(); ++s)
    for (i32 h = -1; h < kActions; ++h) {
      const i32 end = h < 0 ? kZeroSettle : kZeroSettle + h * kZeroProbeTicks + kOut + kHeld;
      f64 mean[3 + kActions] = {};
      for (i32 t = end - kCompared; t < end; ++t) {
        const std::size_t at = s * kZeroTicks + static_cast<std::size_t>(t);
        for (std::size_t i = 0; i < 3; ++i) mean[i] += r.gravity[at][i];
        for (std::size_t j = 0; j < static_cast<std::size_t>(kActions); ++j) mean[3 + j] += kJointWeight * r.joint[at][j];
      }
      for (f64 m : mean) out.push_back(m / kCompared);
    }
  return out;
}
constexpr std::size_t kPerHold = 3 + kActions;

/// A hold in which the body came to lie another way (it tipped over in one and not in the other) says nothing
/// about small errors: its weight falls with how far it is off (Cauchy's, at `scale`).
std::vector<f64> hold_weights(const std::vector<f64>& residual, f64 scale) {
  std::vector<f64> w;
  for (std::size_t h = 0; h < residual.size(); h += kPerHold) {
    f64 sq = 0;
    for (std::size_t i = 0; i < kPerHold; ++i) sq += residual[h + i] * residual[h + i];
    w.push_back(1.0 / (1.0 + sq / (scale * scale)));
  }
  return w;
}
f64 robust_cost(const std::vector<f64>& residual, f64 scale) {
  f64 c = 0;
  for (std::size_t h = 0; h < residual.size(); h += kPerHold) {
    f64 sq = 0;
    for (std::size_t i = 0; i < kPerHold; ++i) sq += residual[h + i] * residual[h + i];
    c += std::log1p(sq / (scale * scale));
  }
  return c;
}

/// Inverts a symmetric positive matrix (n x n, row by row) in place; false: it is singular.
bool invert(std::vector<f64>& m, i32 n) {
  std::vector<f64> inv(static_cast<std::size_t>(n * n), 0.0);
  auto at = [n](std::vector<f64>& v, i32 r, i32 c) -> f64& { return v[static_cast<std::size_t>(r * n + c)]; };
  for (i32 i = 0; i < n; ++i) at(inv, i, i) = 1;
  for (i32 c = 0; c < n; ++c) {
    i32 best = c;
    for (i32 r = c + 1; r < n; ++r) if (std::fabs(at(m, r, c)) > std::fabs(at(m, best, c))) best = r;
    if (std::fabs(at(m, best, c)) < 1e-14) return false;
    for (i32 k = 0; k < n; ++k) { std::swap(at(m, c, k), at(m, best, k)); std::swap(at(inv, c, k), at(inv, best, k)); }
    const f64 d = at(m, c, c);
    for (i32 k = 0; k < n; ++k) { at(m, c, k) /= d; at(inv, c, k) /= d; }
    for (i32 r = 0; r < n; ++r) {
      const f64 f = r == c ? 0 : at(m, r, c);
      if (f == 0) continue;
      for (i32 k = 0; k < n; ++k) { at(m, r, k) -= f * at(m, c, k); at(inv, r, k) -= f * at(inv, c, k); }
    }
  }
  m = inv;
  return true;
}
}  // namespace

// Least squares on the simulation (Gauss-Newton with Levenberg's damping): each round turns every unknown a
// little both ways on the simulated duck - how the recording answers to it is the slope - and steps to where the
// slopes say the recordings agree. The slopes also say what the moves do not show: `sigma`, how sure each
// unknown is.
ZeroFit fit_zero_error(const ZeroRecording& recorded, const game::ServoProfile& servo, const ParallelFor& run, i32 rounds,
                       const std::function<void(i32 round, f64 cost, f64 step_deg)>& progress) {
  const std::vector<f64> want = holds_of(recorded);
  ZeroFit fit;
  auto measure = [&](const std::vector<std::vector<f64>>& xs) {
    std::vector<std::vector<f64>> out(xs.size());
    run(static_cast<i32>(xs.size()), [&](i32 i) {
      std::vector<f64> r = holds_of(simulate_zero_run(error_of(xs[static_cast<std::size_t>(i)]), servo));
      for (std::size_t k = 0; k < r.size(); ++k) r[k] -= want[k];
      out[static_cast<std::size_t>(i)] = std::move(r);
    });
    fit.evaluations += static_cast<i32>(xs.size());
    return out;
  };
  const std::size_t n = kUnknowns;
  std::vector<f64> x(n, 0.0), here = measure({x})[0], normal;
  fit.distance_uncalibrated = zero_recording_distance(simulate_zero_run(ZeroError{}, servo), recorded);
  f64 damping = 1e-3, scale = 0.3;
  for (i32 round = 0; round < rounds; ++round) {
    const f64 h = round < 3 ? 0.035 : 0.0175;   // rad each way
    std::vector<std::vector<f64>> both;
    for (std::size_t p = 0; p < n; ++p) for (const f64 way : {h, -h}) { both.push_back(x); both.back()[p] += way; }
    const std::vector<std::vector<f64>> answer = measure(both);
    const std::vector<f64> weight = hold_weights(here, scale);
    std::vector<f64> slope(here.size() * n), jtj(n * n, 0.0), jtr(n, 0.0);
    for (std::size_t k = 0; k < here.size(); ++k) {
      // (a slope where the body tips over within the small turn is no slope: bounded)
      for (std::size_t p = 0; p < n; ++p) slope[k * n + p] = clamp((answer[2 * p][k] - answer[2 * p + 1][k]) / (2 * h), -3.0, 3.0);
      const f64 w = weight[k / kPerHold];
      for (std::size_t p = 0; p < n; ++p) {
        jtr[p] += w * slope[k * n + p] * here[k];
        for (std::size_t q = 0; q < n; ++q) jtj[p * n + q] += w * slope[k * n + p] * slope[k * n + q];
      }
    }
    normal = jtj;
    // four dampings at once: the best of them is the step
    std::vector<std::vector<f64>> next;
    std::vector<f64> tried;
    for (const f64 d : {damping * 0.1, damping, damping * 10, damping * 100}) {
      std::vector<f64> m = jtj;
      for (std::size_t p = 0; p < n; ++p) m[p * n + p] += d * (jtj[p * n + p] + 1e-2);
      if (!invert(m, kUnknowns)) continue;
      std::vector<f64> to = x;
      for (std::size_t p = 0; p < n; ++p) {
        f64 step = 0;
        for (std::size_t q = 0; q < n; ++q) step -= m[p * n + q] * jtr[q];
        to[p] = clamp(x[p] + clamp(step, -0.12, 0.12), -0.6, 0.6);
      }
      next.push_back(to);
      tried.push_back(d);
    }
    if (next.empty()) break;
    const std::vector<std::vector<f64>> there = measure(next);
    const f64 now = robust_cost(here, scale);
    std::size_t best = next.size();
    f64 best_cost = now;
    for (std::size_t i = 0; i < next.size(); ++i) if (const f64 c = robust_cost(there[i], scale); c < best_cost) { best_cost = c; best = i; }
    f64 moved = 0;
    if (best < next.size()) {
      for (std::size_t p = 0; p < n; ++p) moved = max_of(moved, std::fabs(next[best][p] - x[p]));
      x = next[best];
      here = there[best];
      damping = clamp(tried[best], 1e-7, 1e3);
    } else {
      damping = min_of(damping * 1000, 1e3);
    }
    if (progress) progress(round, best_cost, moved * 57.2957795);
    scale = max_of(0.05, scale * 0.7);   // (sharper as the recordings come together)
    if (round >= 4 && moved < 0.0015) break;
  }
  fit.found = error_of(x);
  fit.distance = zero_recording_distance(simulate_zero_run(fit.found, servo), recorded);
  // how sure: the residual left, through the slopes
  const std::vector<f64> weight = hold_weights(here, scale);
  f64 left = 0, counted = 0;
  for (std::size_t k = 0; k < here.size(); ++k) { left += weight[k / kPerHold] * here[k] * here[k]; counted += weight[k / kPerHold]; }
  const f64 variance = left / max_of(1.0, counted - static_cast<f64>(n));
  for (std::size_t p = 0; p < n; ++p) normal[p * n + p] += 1e-9;
  if (invert(normal, kUnknowns)) for (std::size_t p = 0; p < n; ++p) fit.sigma[p] = static_cast<f32>(std::sqrt(max_of(0.0, normal[p * n + p] * variance)));
  return fit;
}

StopRecording simulate_stop_run(const ZeroError& e, const game::ServoProfile& servo, u64 as_laid_down) {
  constexpr i32 kRest = 60, kGo = 60, kPress = 25, kReturn = 40, kRead = 8;
  constexpr f32 kBeyond = 0.45f;   // rad past the model's end the goal lies: more than a zero may be off
  StopRecording rec;
  Rng chance(as_laid_down ? as_laid_down : 1);
  const Task::Noise sensor;
  DuckEnv env(make_standup_task(1, true, game::DuckCollisions::scene), 1, game::kWalkerSubsteps);   // on its back
  env.task().randomize = false;
  env.servo = servo;
  env.reset();
  f32 rest[kActions], goal[kActions], from[kActions], read[kActions];
  for (i32 j = 0; j < kActions; ++j) rest[j] = env.observation()[6 + j];
  if (as_laid_down) {
    for (i32 j = 0; j < kActions; ++j) goal[j] = rest[j] + chance.uniform(-0.4f, 0.4f);
    for (i32 t = 0; t < kLaidDown; ++t) env.step(goal);
  }
  // to `goal` (as the duck understands it) in `ticks`, held for `hold`; the mean reading of the last ticks
  auto move = [&](i32 ticks, i32 hold) {
    for (i32 j = 0; j < kActions; ++j) { from[j] = env.observation()[6 + j] + e.joint[j]; read[j] = 0; }
    for (i32 t = 0; t < ticks + hold; ++t) {
      const f32 u = min_of(1.0f, static_cast<f32>(t + 1) / static_cast<f32>(ticks));
      f32 action[kActions];
      for (i32 j = 0; j < kActions; ++j) action[j] = from[j] + (goal[j] - from[j]) * u - e.joint[j];
      env.step(action);
      if (t < ticks + hold - kRead) continue;
      for (i32 j = 0; j < kActions; ++j)
        read[j] += (env.observation()[6 + j] + e.joint[j] + (as_laid_down ? chance.uniform(-sensor.joint_pos, sensor.joint_pos) : 0.0f)) / kRead;
    }
  };
  std::memcpy(goal, rest, sizeof goal);
  move(kRest, kPress);
  for (i32 j = 0; j < kActions; ++j) {
    const game::MicroDuckJoint range = game::micro_duck_joint(j);
    goal[j] = range.lower - range.home - kBeyond;
    move(kGo, kPress);
    rec.low[static_cast<std::size_t>(j)] = read[j];
    goal[j] = range.upper - range.home + kBeyond;
    move(kGo * 2, kPress);
    rec.high[static_cast<std::size_t>(j)] = read[j];
    goal[j] = rest[j];
    move(kReturn, 5);
  }
  return rec;
}

StopFit fit_stops(const StopRecording& recorded, const game::ServoProfile& servo, i32 rounds) {
  StopFit fit;
  // (more than one round: where a joint's end is the duck's own body, it depends a little on where the others are)
  for (i32 round = 0; round < rounds; ++round) {
    const StopRecording model = simulate_stop_run(fit.found, servo);
    for (std::size_t j = 0; j < static_cast<std::size_t>(kActions); ++j) {
      const f32 low = recorded.low[j] - model.low[j], high = recorded.high[j] - model.high[j];
      fit.found.joint[j] += 0.5f * (low + high);
      fit.mismatch[j] = std::fabs(high - low);
    }
  }
  return fit;
}

AttitudeRecording simulate_attitudes(const ZeroError& e, const game::ServoProfile& servo, u64 as_laid_down) {
  constexpr i32 kFamily[kAttitudes] = {1, 0, 3};   // back, front, standing (make_standup_task)
  constexpr i32 kTicks = 150, kRead = 25;
  AttitudeRecording rec{};
  const Quat mount = from_rotation_vector(e.mount);
  const Quat to_imu{-mount.x, -mount.y, -mount.z, mount.w};
  Rng chance(as_laid_down ? as_laid_down : 1);
  const Task::Noise sensor;
  for (std::size_t k = 0; k < static_cast<std::size_t>(kAttitudes); ++k) {
    DuckEnv env(make_standup_task(kFamily[k], true, game::DuckCollisions::scene), 1, game::kWalkerSubsteps);
    env.task().randomize = false;
    env.servo = servo;
    env.reset();
    f32 action[kActions];
    for (i32 j = 0; j < kActions; ++j) action[j] = (kFamily[k] == 3 ? 0.0f : env.observation()[6 + j]) - e.joint[j];   // (standing: home)
    if (as_laid_down && kFamily[k] != 3) {
      f32 somewhere[kActions];
      for (i32 j = 0; j < kActions; ++j) somewhere[j] = action[j] + chance.uniform(-0.4f, 0.4f);
      for (i32 t = 0; t < kLaidDown; ++t) env.step(somewhere);
    }
    for (i32 t = 0; t < kTicks; ++t) {
      env.step(action);
      if (t < kTicks - kRead) continue;
      const f32* o = env.observation();
      const Vec3 g = to_imu.rotate({o[3], o[4], o[5]});
      const f32 v[3] = {g.x, g.y, g.z};
      for (std::size_t i = 0; i < 3; ++i) rec[k][i] += (v[i] + (as_laid_down ? chance.uniform(-sensor.gravity, sensor.gravity) : 0.0f)) / kRead;
    }
  }
  return rec;
}

void fit_mount(const AttitudeRecording& recorded, const game::ServoProfile& servo, f32 mount[3]) {
  for (i32 i = 0; i < 3; ++i) mount[i] = 0;
  const AttitudeRecording trunk = simulate_attitudes(ZeroError{}, servo);   // gravity in the trunk's own frame
  // the turn that carries the one onto the other. A small turn v moves g by g x v: least squares, repeated.
  for (i32 round = 0; round < 10; ++round) {
    const Quat q = from_rotation_vector(mount), to_imu{-q.x, -q.y, -q.z, q.w};
    std::vector<f64> m(9, 0.0);
    f64 r[3] = {};
    for (std::size_t k = 0; k < static_cast<std::size_t>(kAttitudes); ++k) {
      const Vec3 g = to_imu.rotate({trunk[k][0], trunk[k][1], trunk[k][2]});
      const f64 a[3][3] = {{0, -g.z, g.y}, {g.z, 0, -g.x}, {-g.y, g.x, 0}};   // a v = g x v
      const f64 at[3] = {g.x, g.y, g.z};
      for (std::size_t i = 0; i < 3; ++i)
        for (std::size_t p = 0; p < 3; ++p) {
          r[p] += a[i][p] * (recorded[k][i] - at[i]);
          for (std::size_t c = 0; c < 3; ++c) m[p * 3 + c] += a[i][p] * a[i][c];
        }
    }
    if (!invert(m, 3)) return;
    for (std::size_t p = 0; p < 3; ++p) mount[p] += static_cast<f32>(m[p * 3] * r[0] + m[p * 3 + 1] * r[1] + m[p * 3 + 2] * r[2]);
  }
}

}  // namespace kern::lehrer
