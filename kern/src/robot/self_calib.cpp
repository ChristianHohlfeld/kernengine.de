// Self-calibration by the joints' ends and gravity (self_calib.h, docs/selbstkalibrierung.md).
#include "kern/robot/self_calib.h"

#include <cmath>

namespace kern::robot {

namespace {
constexpr f32 kSpeed = 0.022f;     // rad a tick: 1.1 rad/s
constexpr f32 kStill = 0.005f;     // rad: a joint that moves less in kStillTicks stands
constexpr i32 kStillTicks = 25, kSettleTicks = 40, kEndTicks = 500;
}  // namespace

void StopProbe::begin(const f32 present[kProbeJoints], const bool probed[kProbeJoints], const StopTable& table, const f32* held) {
  *this = StopProbe{};
  table_ = table;
  all_ = 0;
  for (i32 j = 0; j < kProbeJoints; ++j) {
    probed_[j] = probed[j];
    goal_[j] = present[j];
    held_[j] = held && !probed[j] ? held[j] : present[j];
    result_[j] = probed[j] ? Result::open : Result::kept;
    all_ += probed[j] ? 2 : 0;
  }
  all_ = max_of(all_, 1);
  phase_ = Phase::settle;
}

f32 StopProbe::progress() const { return phase_ == Phase::done ? 1.0f : min_of(1.0f, static_cast<f32>(steps_) / static_cast<f32>(all_)); }

void StopProbe::shift(i32 j, f32 by) {
  for (f32* v : {&goal_[j], &held_[j], &error_[j], &low_[j], &high_[j]}) *v += by;
  if (j == joint_) { mark_ += by; sum_ += by * static_cast<f32>(still_); }
}

bool StopProbe::all_good() const {
  if (phase_ != Phase::done) return false;
  for (const Result r : result_) if (r != Result::good && r != Result::kept) return false;
  return true;
}

void StopProbe::next_joint() {
  for (;;) {
    if (++joint_ >= kProbeJoints) {
      joint_ = 0;
      if (++pass_ >= kPasses) { joint_ = -1; phase_ = Phase::done; return; }
    }
    if (!probed_[joint_]) continue;
    // The first pass starts from however the duck was laid down; what counts is a later one, from the model's rest
    // (where a joint's end is the duck's own body, it depends a little on where the others are).
    if (pass_ > 1 && result_[joint_] == Result::good) continue;
    if (pass_ > 1) ++all_;
    phase_ = Phase::to_low;
    ticks_ = still_ = 0;
    missed_ = false;
    return;
  }
}

/// Pushes the moving joint `way` (-1, +1) until it stands though its goal is this pass's lead ahead. True when that is over;
/// missed_: it never stood, or went on past where its end can be.
bool StopProbe::press(f32 reported, f32 way, f32& end) {
  if (ticks_ == 0) { goal_[joint_] = reported; mark_ = reported; sum_ = 0; still_ = 0; }
  ++ticks_;
  const f32 ahead = reported + way * kLeads[pass_];
  const f32 next = goal_[joint_] + way * kSpeed;
  goal_[joint_] = way > 0 ? min_of(next, ahead) : max_of(next, ahead);
  const bool pushing = std::fabs(goal_[joint_] - reported) > 0.95f * kLeads[pass_];
  if (!pushing || std::fabs(reported - mark_) > kStill) { mark_ = reported; still_ = 0; sum_ = 0; }
  else { ++still_; sum_ += reported; }
  if (still_ >= kStillTicks) { end = sum_ / static_cast<f32>(still_); return true; }
  if (ticks_ > kEndTicks) { missed_ = true; return true; }   // (more than a turn and a half: nothing stops it)
  return false;
}

bool StopProbe::tick(const f32 reported[kProbeJoints], f32 goal[kProbeJoints]) {
  const i32 j = joint_;
  switch (phase_) {
    case Phase::settle: {
      bool there = true;
      for (i32 k = 0; k < kProbeJoints; ++k) {
        goal_[k] += clamp(held_[k] - goal_[k], -kSpeed, kSpeed);
        there = there && goal_[k] == held_[k];
      }
      if (there && ++ticks_ >= kSettleTicks) next_joint();
      break;
    }
    case Phase::to_low:
      if (press(reported[j], -1, low_[j])) { phase_ = missed_ ? Phase::back : Phase::to_high; ticks_ = 0; }
      break;
    case Phase::to_high:
      if (press(reported[j], 1, high_[j])) {
        if (!missed_) {
          const f32 a = low_[j] - table_.low[j], b = high_[j] - table_.high[j];
          error_[j] = 0.5f * (a + b);
          mismatch_[j] = std::fabs(b - a);
          result_[j] = mismatch_[j] <= kAgree ? Result::good : Result::disagree;
        }
        phase_ = Phase::back;
        ticks_ = 0;
      }
      break;
    case Phase::back: {
      // back to the rest - by what is known of its zero now; without an end, to where it stood before
      if (missed_) result_[j] = Result::no_end;
      const f32 to = missed_ ? mark_ : table_.rest[j] + error_[j];
      const f32 step = kSpeed * 1.5f, left = to - goal_[j];
      goal_[j] = std::fabs(left) <= step ? to : goal_[j] + (left > 0 ? step : -step);
      ++ticks_;
      if (goal_[j] == to && (std::fabs(reported[j] - to) < 0.03f || ticks_ > 300)) {
        if (++still_ < 8 && ticks_ <= 300) break;
        ++steps_;
        next_joint();
      } else {
        still_ = 0;
      }
      break;
    }
    case Phase::done: break;
  }
  for (i32 k = 0; k < kProbeJoints; ++k) goal[k] = goal_[k];
  return phase_ != Phase::done;
}

bool mount_from_gravity(const f64 back[3], const f64 standing[3], const StopTable& table, const f64 old_mount[4], f64 mount[4], f64& off_deg) {
  using V = f64[3];
  auto cross = [](const f64* a, const f64* b, f64* c) { c[0] = a[1] * b[2] - a[2] * b[1]; c[1] = a[2] * b[0] - a[0] * b[2]; c[2] = a[0] * b[1] - a[1] * b[0]; };
  auto dot = [](const f64* a, const f64* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; };
  auto unit = [&](f64* a) { const f64 n = std::sqrt(dot(a, a)); if (!(n > 1e-6)) return false; for (i32 i = 0; i < 3; ++i) a[i] /= n; return true; };
  // of each pair of attitudes a frame that weighs both the same: along their sum, their difference, and across both
  auto frame = [&](const f64* p, const f64* q, V out[3], f64& angle) {
    V a = {p[0], p[1], p[2]}, b = {q[0], q[1], q[2]};
    if (!unit(a) || !unit(b)) return false;
    angle = std::acos(clamp(dot(a, b), -1.0, 1.0));
    for (i32 i = 0; i < 3; ++i) { out[0][i] = a[i] + b[i]; out[1][i] = a[i] - b[i]; }
    if (angle < 0.35 || angle > 2.8 || !unit(out[0]) || !unit(out[1])) return false;
    cross(out[0], out[1], out[2]);
    return unit(out[2]);
  };
  const V want_back = {table.gravity_back[0], table.gravity_back[1], table.gravity_back[2]};
  const V want_standing = {table.gravity_standing[0], table.gravity_standing[1], table.gravity_standing[2]};
  V have[3], want[3];
  f64 have_angle = 0, want_angle = 0;
  if (!frame(back, standing, have, have_angle) || !frame(want_back, want_standing, want, want_angle)) return false;
  off_deg = std::fabs(have_angle - want_angle) * 57.29577951308232;
  f64 r[3][3] = {};   // carries what was read onto what it is
  for (i32 i = 0; i < 3; ++i) for (i32 k = 0; k < 3; ++k) for (i32 f = 0; f < 3; ++f) r[i][k] += want[f][i] * have[f][k];
  // as a quaternion, by its largest part
  const f64 t[4] = {1 + r[0][0] + r[1][1] + r[2][2], 1 + r[0][0] - r[1][1] - r[2][2], 1 - r[0][0] + r[1][1] - r[2][2], 1 - r[0][0] - r[1][1] + r[2][2]};
  i32 big = 0;
  for (i32 i = 1; i < 4; ++i) if (t[i] > t[big]) big = i;
  const f64 s = 0.5 / std::sqrt(t[big]);
  f64 q[4];
  if (big == 0) { q[0] = t[0] * s; q[1] = (r[2][1] - r[1][2]) * s; q[2] = (r[0][2] - r[2][0]) * s; q[3] = (r[1][0] - r[0][1]) * s; }
  else if (big == 1) { q[0] = (r[2][1] - r[1][2]) * s; q[1] = t[1] * s; q[2] = (r[0][1] + r[1][0]) * s; q[3] = (r[0][2] + r[2][0]) * s; }
  else if (big == 2) { q[0] = (r[0][2] - r[2][0]) * s; q[1] = (r[0][1] + r[1][0]) * s; q[2] = t[2] * s; q[3] = (r[1][2] + r[2][1]) * s; }
  else { q[0] = (r[1][0] - r[0][1]) * s; q[1] = (r[0][2] + r[2][0]) * s; q[2] = (r[1][2] + r[2][1]) * s; q[3] = t[3] * s; }
  const f64* o = old_mount;
  mount[0] = q[0] * o[0] - q[1] * o[1] - q[2] * o[2] - q[3] * o[3];
  mount[1] = q[0] * o[1] + q[1] * o[0] + q[2] * o[3] - q[3] * o[2];
  mount[2] = q[0] * o[2] - q[1] * o[3] + q[2] * o[0] + q[3] * o[1];
  mount[3] = q[0] * o[3] + q[1] * o[2] - q[2] * o[1] + q[3] * o[0];
  return true;
}

// kern_lehrer --nullpunkte-tabelle
#include "self_calib_table.inc"

}  // namespace kern::robot
