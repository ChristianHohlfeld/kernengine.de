// Behaviour cloning from frozen teachers (distill.h): Pollen's PpoWithExpertBc, frame by frame.
#include "kern/lehrer/distill.h"

#include <cmath>
#include <utility>

#include "kern/core/dmath.h"

namespace kern::lehrer {

namespace {

constexpr f32 kEps = 1e-6f;   // command observations carry no noise: "== 0" is an exact test (distill.py eps)
constexpr f32 kDegree = 3.14159265358979f / 180.0f;

/// cos(tilt) from the projected gravity, renormalised (distill.py fallen_mask_from_obs: obs noise and
/// the IMU's randomisation leave it off unit length).
f32 cos_tilt(const ExpertBcConfig& c, const f32* o) {
  const f32 gx = o[c.gravity], gy = o[c.gravity + 1], gz = o[c.gravity + 2];
  const f32 norm = max_of(std::sqrt(gx * gx + gy * gy + gz * gz), 1e-6f);
  return -gz / norm;
}

/// Piecewise-linear in x on knots xp (values fp), x clamped to the knots (distill.py _interp_rows).
f32 interp(f32 x, const std::vector<f32>& xp, const std::vector<f32>& fp) {
  x = clamp(x, xp.front(), xp.back());
  std::size_t hi = 1;
  while (hi + 1 < xp.size() && xp[hi] <= x) ++hi;   // torch.searchsorted(right=True), clamped to [1, K-1]
  const std::size_t lo = hi - 1;
  const f32 w = (x - xp[lo]) / (xp[hi] - xp[lo]);
  return fp[lo] * (1 - w) + fp[hi] * w;
}

}  // namespace

f32 remap_anchor_yaw(const ExpertBcConfig& c, f32 lin, f32 wz) {
  if (c.yaw_lin.empty() || wz == 0) return wz;
  const bool positive = wz > 0;
  const std::vector<std::vector<f32>>& table = positive ? c.yaw_pos : c.yaw_neg;
  std::vector<f32> targets{0.0f};
  targets.insert(targets.end(), c.yaw_targets.begin(), c.yaw_targets.end());
  std::vector<f32> per_lin(c.yaw_lin.size());
  for (std::size_t i = 0; i < c.yaw_lin.size(); ++i) {
    std::vector<f32> row{0.0f};
    row.insert(row.end(), table[i].begin(), table[i].end());
    per_lin[i] = interp(std::fabs(wz), targets, row);
  }
  const f32 fed = interp(lin, c.yaw_lin, per_lin);
  return positive ? fed : -fed;
}

void expert_input(const ExpertBcConfig& c, const f32* o, bool masked, f32* in) {
  for (i32 k = 0; k < kObs; ++k) in[k] = o[k];
  for (i32 k = 0; k < 3; ++k) in[c.twist + k] = 0;
  if (masked)
    for (i32 k : c.expert_mask_cols) in[k] = 0;
}

bool expert_masked(const ExpertBcConfig& c, const f32* o) {
  const f32 ct = cos_tilt(c, o);
  return ct < kern::dm::cos(c.gate_tilt_deg * kDegree) && ct < kern::dm::cos(c.expert_mask_tilt_deg * kDegree);
}

std::vector<BcFrame> bc_frames(const ExpertBcConfig& c, const f32* observations, std::size_t rows, bool anchor, bool& enough_fallen) {
  const f32 gate = kern::dm::cos(c.gate_tilt_deg * kDegree), anchor_gate = kern::dm::cos(c.anchor_tilt_deg * kDegree);
  const f32 mask_gate = kern::dm::cos(c.expert_mask_tilt_deg * kDegree);
  std::vector<BcFrame> out(rows);
  std::size_t fallen_count = 0;
  for (std::size_t r = 0; r < rows; ++r) {
    const f32* o = observations + r * static_cast<std::size_t>(kObs);
    const f32 ct = cos_tilt(c, o);
    bool fallen = ct < gate;
    bool upright = anchor && !(ct < anchor_gate);
    bool teach = false;
    if (c.body >= 0) {
      // Standing (twist exactly 0) with a body command on an active axis: off the anchor; tilt-only
      // (no command on a no-teacher axis) to the stand expert, the rest to PPO alone.
      bool standing = true;
      for (i32 k = 0; k < 3; ++k) standing = standing && std::fabs(o[c.twist + k]) <= kEps;
      bool active = false, teacher = true;
      for (i32 a : c.body_active_axes) active = active || std::fabs(o[c.body + a]) > kEps;
      for (i32 a : c.body_no_teacher_axes) teacher = teacher && std::fabs(o[c.body + a]) <= kEps;
      const bool frame = standing && active;
      upright = upright && !frame;
      teach = frame && teacher && !fallen;
    }
    out[r].masked = fallen && ct < mask_gate;
    out[r].expert = fallen || teach;
    out[r].anchor = upright;
    fallen_count += out[r].expert;
  }
  enough_fallen = fallen_count >= static_cast<std::size_t>(c.min_samples);
  if (!enough_fallen)
    for (BcFrame& f : out) f.expert = f.masked = false;
  return out;
}

ExpertDistiller::ExpertDistiller(ExpertBcConfig config, std::shared_ptr<const game::WalkerPolicy> expert, std::shared_ptr<const game::WalkerPolicy> anchor)
    : cfg_(std::move(config)), expert_(std::move(expert)), anchor_(std::move(anchor)) {}

void ExpertDistiller::label(const f32* observations, std::size_t rows, std::vector<f32>& target, std::vector<f32>& weight, f32& expert_share,
                            f32& anchor_share, const ParallelFor& parallel) {
  bool enough = false;
  const std::vector<BcFrame> frames = bc_frames(cfg_, observations, rows, anchor_ != nullptr && cfg_.anchor_coef > 0, enough);
  target.assign(rows * static_cast<std::size_t>(kActions), 0.0f);
  weight.assign(rows, 0.0f);
  std::size_t experts = 0, anchors = 0;
  for (const BcFrame& f : frames) {
    experts += f.expert && expert_;
    anchors += !f.expert && f.anchor;
  }
  expert_share = rows ? static_cast<f32>(experts) / static_cast<f32>(rows) : 0.0f;
  anchor_share = rows ? static_cast<f32>(anchors) / static_cast<f32>(rows) : 0.0f;
  // The teachers, row by row in fixed parts (each row's label is its own: no sum depends on the split).
  constexpr i32 kParts = 64;
  parallel(kParts, [&](i32 part) {
    f32 in[kObs];
    for (std::size_t r = rows * static_cast<std::size_t>(part) / kParts; r < rows * static_cast<std::size_t>(part + 1) / kParts; ++r) {
      const BcFrame& f = frames[r];
      const f32* o = observations + r * static_cast<std::size_t>(kObs);
      f32* t = target.data() + r * static_cast<std::size_t>(kActions);
      if (f.expert && expert_) {
        expert_input(cfg_, o, f.masked, in);   // distill.py expert_input
        expert_->run(in, t);
        weight[r] = cfg_.coef;
      } else if (f.anchor && anchor_) {
        for (i32 k = 0; k < kObs; ++k) in[k] = o[k];
        if (!cfg_.yaw_lin.empty()) {
          const f32 lin = std::sqrt(o[cfg_.twist] * o[cfg_.twist] + o[cfg_.twist + 1] * o[cfg_.twist + 1]);
          in[cfg_.twist + 2] = remap_anchor_yaw(cfg_, lin, o[cfg_.twist + 2]);
        }
        anchor_->run(in, t);
        weight[r] = cfg_.anchor_coef;
      }
    }
  });
}

}  // namespace kern::lehrer
