// The joints found at the ends the duck's own parts give them (end_probe.h, docs/selbstkalibrierung.md).
#include "kern/robot/end_probe.h"

#include <cmath>

namespace kern::robot {

namespace {
constexpr f32 kDeg = 0.01745329252f;
constexpr f32 kSpeed = 0.012f;       // rad a tick: 34 degrees a second
constexpr f32 kStill = 0.005f;       // rad: a joint that moves less in kStillTicks stands
constexpr i32 kStillTicks = 25, kPoseTicks = 400;
constexpr f32 kPast = 3 * kDeg;      // parts give a little under force, and a reading has its noise
enum { l_yaw, l_roll, l_pitch, l_knee, l_ankle, neck, nod, turn, tilt, r_yaw, r_roll, r_pitch, r_knee, r_ankle };
}  // namespace

// The angles: Pollen's parts, tools/referenz/anschlaege.py. The ankle's ends are the shank's with the knee straight;
// the knee's is the shank on the thigh with the foot out of the hip's way; the neck's needs the head nodded away from
// the trunk; the nod's upper end is the neck's servo in the jaw, wherever the neck is.
const EndProbe::End EndProbe::kEnd[EndProbe::kEnds] = {
    {l_ankle, 1, 73.5f * kDeg, {-1, -1}, {}},
    {l_ankle, -1, -79.25f * kDeg, {-1, -1}, {}},
    {r_ankle, -1, -73.5f * kDeg, {-1, -1}, {}},
    {r_ankle, 1, 79.25f * kDeg, {-1, -1}, {}},
    {l_knee, 1, 91.0f * kDeg, {l_ankle, l_pitch}, {40 * kDeg, 30 * kDeg}},
    {r_knee, -1, -91.0f * kDeg, {r_ankle, r_pitch}, {-40 * kDeg, -30 * kDeg}},
    // the hip's swing, with the leg bent: the shank's servo on the hip, the foot on the trunk
    {l_pitch, -1, -24.5f * kDeg, {l_knee, l_ankle}, {90 * kDeg, -40 * kDeg}},
    {l_pitch, 1, 82.0f * kDeg, {l_knee, l_ankle}, {-90 * kDeg, -70 * kDeg}},
    {r_pitch, 1, 24.5f * kDeg, {r_knee, r_ankle}, {-90 * kDeg, 40 * kDeg}},
    {r_pitch, -1, -82.0f * kDeg, {r_knee, r_ankle}, {90 * kDeg, 70 * kDeg}},
    {l_roll, -1, -23.5f * kDeg, {-1, -1}, {}},
    {r_roll, 1, 23.5f * kDeg, {-1, -1}, {}},
    {nod, 1, 96.0f * kDeg, {-1, -1}, {}},
    {neck, 1, 66.75f * kDeg, {nod, -1}, {30 * kDeg, 0}},
};

void EndProbe::begin(const f32 present[kEndJoints], const f32 error[kEndJoints], const f32 within[kEndJoints]) {
  *this = EndProbe{};
  for (i32 j = 0; j < kEndJoints; ++j) { goal_[j] = least_[j] = most_[j] = present[j]; error_[j] = error[j]; within_[j] = within[j]; }
  auto reach = [&](i32 j, f32 at) { least_[j] = min_of(least_[j], at - within_[j] - kPast); most_[j] = max_of(most_[j], at + within_[j] + kPast); };
  // where a joint may be at most: its straight pose, the poses it holds for others, its ends - each as far off as it can be
  for (i32 e = 0; e < kEnds; ++e) {
    const End& x = kEnd[e];
    result_[x.joint] = Result::open;
    reach(x.joint, x.angle + error_[x.joint]);
    for (i32 k = 0; k < 2; ++k) if (x.with[k] >= 0) reach(x.with[k], x.at[k] + error_[x.with[k]]);
  }
  for (i32 j = 0; j < kEndJoints; ++j) if (j != turn && j != l_yaw && j != r_yaw && j != tilt) reach(j, error_[j]);
  done_ = false;
}

bool EndProbe::all_good() const {
  if (!done_) return false;
  for (const Result r : result_) if (r != Result::good && r != Result::kept) return false;
  return true;
}

void EndProbe::next() {
  phase_ = Phase::pose;
  ticks_ = still_ = 0;
  if (++press_ < 2 && seen_[end_].found) return;
  const i32 j = kEnd[end_].joint;
  press_ = 0;
  ++end_;
  if (end_ >= kEnds || kEnd[end_].joint != j) finish(j);
  if (end_ >= kEnds) done_ = true;
}

/// Every end of joint `j` is measured: what they say of it.
void EndProbe::finish(i32 j) {
  f32 sum = 0, least = 1e9f, most = -1e9f;
  i32 n = 0;
  Result r = Result::good;
  for (i32 e = 0; e < kEnds; ++e) {
    if (kEnd[e].joint != j) continue;
    const Seen& s = seen_[e];
    if (!s.found) { r = Result::missed; continue; }
    if (std::fabs(s.reported[1] - s.reported[0]) > kGives && r == Result::good) r = Result::gave_way;
    sum += s.error; ++n;
    least = min_of(least, s.error); most = max_of(most, s.error);
  }
  if (r == Result::good && most - least > kAgree) r = Result::disagree;
  result_[j] = r;
  if (r == Result::good) { error_[j] = sum / static_cast<f32>(n); within_[j] = kAgree; }
}

bool EndProbe::tick(const f32 reported[kEndJoints], f32 goal[kEndJoints]) {
  if (!done_) {
    const End& x = kEnd[end_];
    const i32 j = x.joint;
    ++ticks_;
    if (phase_ == Phase::press) {
      const f32 way = static_cast<f32>(x.way), lead = kLeads[press_];
      // (as far as this end can be: where it is by what is known, and as far off as that can be)
      const f32 bound = x.angle + error_[j] + way * (within_[j] + kPast);
      const f32 ahead = reported[j] + way * lead, on = goal_[j] + way * kSpeed;
      goal_[j] = way > 0 ? min_of(on, ahead) : max_of(on, ahead);
      if (std::fabs(goal_[j] - reported[j]) < 0.95f * lead || std::fabs(reported[j] - mark_) > kStill) { mark_ = reported[j]; still_ = 0; sum_ = 0; }
      else { ++still_; sum_ += reported[j]; }
      Seen& s = seen_[end_];
      if (way * (reported[j] - bound) > 0) { s.found = false; next(); }   // (past where it can be: no end - back at once)
      else if (still_ >= kStillTicks) {
        s.found = true;
        s.reported[press_] = sum_ / static_cast<f32>(still_);
        s.error = s.reported[0] - x.angle;                                // (the gentle one: the parts give less)
        next();
      }
    } else {
      // every joint that moves to its place for this end: straight, or as the end asks
      f32 left = 0;
      for (i32 k = 0; k < kEndJoints; ++k) {
        if (k == turn || k == tilt || k == l_yaw || k == r_yaw) continue;   // (held where they lie)
        f32 to = error_[k];
        for (i32 w = 0; w < 2; ++w) if (x.with[w] == k) to = x.at[w] + error_[k];
        const f32 d = to - goal_[k];
        goal_[k] += clamp(d, -kSpeed * 1.5f, kSpeed * 1.5f);
        left = max_of(left, std::fabs(d));
      }
      if (left < 1e-5f) ++still_;
      if (still_ >= 25 || ticks_ > kPoseTicks) {
        phase_ = Phase::press;
        ticks_ = still_ = 0;
        sum_ = 0;
        mark_ = goal_[j] = reported[j];
      }
    }
  }
  for (i32 k = 0; k < kEndJoints; ++k) goal[k] = goal_[k];
  return !done_;
}

bool EndProbe::twins(i32& left) const {
  for (const i32 j : {l_roll, l_knee}) {
    const f32 a = error_[j], b = error_[j + r_yaw];
    if (result_[j] == Result::good && result_[j + r_yaw] == Result::good && std::fabs(a) > kTwins && std::fabs(b) > kTwins && std::fabs(a + b) < kGives) { left = j; return true; }
  }
  return false;
}

const f32 kPartsLow[kEndJoints] = {-23.75f * kDeg, -23.5f * kDeg, -24.5f * kDeg, -110.25f * kDeg, -79.25f * kDeg, -140 * kDeg, -89.75f * kDeg, -175 * kDeg, -25 * kDeg,
                                   -80 * kDeg, -25.75f * kDeg, -82 * kDeg, -91 * kDeg, -73.5f * kDeg};
const f32 kPartsHigh[kEndJoints] = {80 * kDeg, 25.75f * kDeg, 82 * kDeg, 91 * kDeg, 73.5f * kDeg, 66.75f * kDeg, 96 * kDeg, 175 * kDeg, 25 * kDeg,
                                    23.75f * kDeg, 23.5f * kDeg, 24.5f * kDeg, 110.25f * kDeg, 79.25f * kDeg};

}  // namespace kern::robot
