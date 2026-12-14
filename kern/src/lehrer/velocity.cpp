// Pollen's velocity recipe in Kern (env.h: make_velocity_task; docs/lehrer.md, "velocity"): the task
// of microduck_rl's make_microduck_velocity_env_cfg (flat ground) on mjlab 1.3.0's velocity task,
// every reward term with mjlab's formula and Pollen's weights and parameters, its commands, its
// curricula and its end. The robot is robot_walk.xml's: no gear play. Sources:
//   mjlab/tasks/velocity/velocity_env_cfg.py, mdp/rewards.py, mdp/velocity_command.py
//   mjlab_microduck/tasks/microduck_velocity_env_cfg.py, mdp.py (VelocityCommandCommandOnly,
//   UniformPoseCommand, head_pose_tracking, head_pose_bias_penalty, the curricula)
// mjlab's reward is sum(weight x term x dt), dt the control step (0.02 s): Terms::add.
#include "velocity_task.h"

namespace kern::lehrer {

std::unique_ptr<Task> make_velocity_task() { return std::make_unique<detail::VelocityTask>(); }

}  // namespace kern::lehrer
