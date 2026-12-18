#pragma once
// Behaviour cloning from frozen teachers - Pollen's PpoWithExpertBc (pollen-robotics/microduck_rl
// b02fdea, src/mjlab_microduck/tasks/distill.py): after each PPO update the learner's own observations
// of the iteration are labelled by two frozen networks and the actor's mean is stepped toward the
// labels (Ppo::set_distiller).
//
//   * fallen frames (tilt > gate_tilt_deg, read from the projected gravity in the observation) are
//     taught by the stand expert (Pollen's alpha_stand), the twist command zeroed in its input (it never
//     saw one); above expert_mask_tilt_deg its joint columns are zeroed too (it reads HOME and labels the
//     home-pose rise - the fixed point it reads off its own joints is gone);
//   * upright frames (tilt < anchor_tilt_deg) by the walk anchor (the warm start's walk), so the walk is
//     not rewritten by the imitation; its yaw command remapped to the one it needs to turn at the
//     commanded rate (anchor_yaw_remap);
//   * standing frames with a body command go to the stand expert (tilt only) or to PPO alone (z: the
//     stand expert does not crouch), never to the anchor;
//   * the band in between belongs to PPO alone.
//
// Every number is distill.py's default_bc_cfg() with microduck_velstand_env_cfg.py's overrides (recipe.cpp).

#include <array>
#include <memory>
#include <vector>

#include "kern/core/base.h"
#include "kern/game/walker_policy.h"
#include "kern/lehrer/ppo.h"

namespace kern::lehrer {

struct ExpertBcConfig {
  f32 coef = 1.0f;              // the stand expert's weight in the loss
  f32 anchor_coef = 1.0f;       // the walk anchor's
  f32 gate_tilt_deg = 35.0f;    // the stand expert teaches frames tilted beyond this
  f32 anchor_tilt_deg = 25.0f;  // the anchor teaches frames tilted less than this
  i32 min_samples = 64;         // fewer fallen frames than this: an anchor-only pass
  i32 gravity = 3;              // the projected gravity's first column in the observation
  i32 twist = 48;               // the twist command's first column
  // Body-control routing: the body command's columns (-1: none) and, of them, which take a standing
  // frame off the anchor (active) and which of those leave it to PPO (no teacher).
  i32 body = -1;
  std::vector<i32> body_active_axes{2, 3, 4}, body_no_teacher_axes{2};
  // The stand expert's input on frames tilted beyond expert_mask_tilt_deg: these columns zeroed.
  std::vector<i32> expert_mask_cols;
  f32 expert_mask_tilt_deg = 75.0f;
  // The anchor's yaw remap (empty: none): fed |wz| per (|v_xy| knot, |wz| target knot), for each sign.
  std::vector<f32> yaw_lin, yaw_targets;
  std::vector<std::vector<f32>> yaw_pos, yaw_neg;
  DistillConfig pass;           // learning rate 3e-4, 5 epochs x 4 minibatches, at least 512 rows
};

/// The yaw command the anchor is fed so that it turns at the commanded rate `wz` while asked to walk
/// at |v_xy| = `lin` (distill.py remap_anchor_yaw): bilinear in the table, clamped to its knots, the
/// sign kept, 0 -> 0.
f32 remap_anchor_yaw(const ExpertBcConfig& c, f32 lin, f32 wz);

/// What a frame is for the distillation (distill.py _bc_update's masks), from its observation.
struct BcFrame {
  bool expert = false;   // labelled by the stand expert
  bool masked = false;   // ... with its joint columns zeroed (tilted beyond expert_mask_tilt_deg)
  bool anchor = false;   // labelled by the walk anchor
};
/// The frames of `rows` observations; `enough_fallen` false: fewer than min_samples went to the
/// expert, and none do (an anchor-only pass).
/// What the stand expert sees of one observation row o (distill.py expert_input): the twist command
/// zeroed (it never saw one) and, on a masked frame, the joint columns too. in has kObs values.
void expert_input(const ExpertBcConfig& c, const f32* o, bool masked, f32* in);
/// Is this one row a frame the expert labels masked (fallen past the gate and tilted past the mask)?
bool expert_masked(const ExpertBcConfig& c, const f32* o);
std::vector<BcFrame> bc_frames(const ExpertBcConfig& c, const f32* observations, std::size_t rows, bool anchor, bool& enough_fallen);

class ExpertDistiller : public Distiller {
 public:
  ExpertDistiller(ExpertBcConfig config, std::shared_ptr<const game::WalkerPolicy> expert, std::shared_ptr<const game::WalkerPolicy> anchor);
  void label(const f32* observations, std::size_t rows, std::vector<f32>& target, std::vector<f32>& weight, f32& expert_share, f32& anchor_share,
             const ParallelFor& parallel) override;
  const ExpertBcConfig& config() const { return cfg_; }

 private:
  ExpertBcConfig cfg_;
  std::shared_ptr<const game::WalkerPolicy> expert_, anchor_;
};

}  // namespace kern::lehrer
