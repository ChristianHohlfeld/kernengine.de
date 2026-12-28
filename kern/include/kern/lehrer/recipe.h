// The training recipe of each task, shared by every place that trains (kern_lehrer natively, the
// browser's workers through lehrer_api.cpp): the same tasks, environments, seeds, curricula, PPO
// settings and warm start everywhere, so the same run gives the same network everywhere
// (docs/lehrer.md, determinism).
#pragma once

#include <memory>
#include <string>

#include "kern/lehrer/distill.h"
#include "kern/lehrer/env.h"
#include "kern/lehrer/ppo.h"
#include "kern/lehrer/vorbild.h"

namespace kern::lehrer {

struct Recipe {
  std::string task;
  PpoConfig ppo;
  std::string warm_start = "none";  // "velstand": the actor starts as Pollen's velstand network
  i32 substeps = 0;                 // Box3D sub-steps (0: the Studio's, game::kWalkerSubsteps)
  /// The servos the ducks are built with (a calibrated profile makes the training's robot the real one).
  game::ServoProfile servo = game::xl330_profile();
  /// Before the practice (PPO): imitation of a demonstration (vorbild.h), `imitation_rounds` DAgger
  /// rounds of `imitation_episodes` episodes; then the action noise is `practice_std`.
  bool imitate = false;
  JumpDemo demo;
  i32 imitation_rounds = 5, imitation_episodes = 64;
  f32 practice_std = 0.2f;
  /// While practising, the weight of the reward for acting as the demonstration would (0: none).
  f32 imitate_reward = 0;
  /// After imitation, or after a warm start from a network (its critic begins fresh), iterations in
  /// which only the critic learns (the actor waits for it).
  i32 critic_warmup = 30;
  /// Iterations the task's curricula are ahead (kern_lehrer --lehrplan-ab): a network that has been through them learns on
  /// where it ended, not among the easy first stages, where it forgets.
  i32 curriculum_start = 0;
  /// The shoves' strength over the training (Pollen's kick: in once the move has formed; without
  /// push_ramp at full strength from the start, as Pollen's velocity recipe has them).
  bool push_ramp = true;
  f32 push_scale(i32 iteration) const;
  /// The share of the training's episodes on the clean robot (kern_lehrer --sauber-anteil): no varied build, servos or
  /// sensors, no shoves - the robot the checks judge and the Studio and kern_robotd's virtual duck run. Pollen's
  /// recipes have none (0): every episode is varied, and a network may then need that variation to set off from a still
  /// stand - it never meets a still duck whose readings are clean (docs/lehrer.md, "Anlaufen aus dem Stand").
  f32 clean_share = 0;
  /// Behaviour cloning from frozen teachers after every PPO update (distill.h; Pollen's velstand): its
  /// settings. The teachers themselves are networks the training is given (kern_lehrer --lehrer-stand,
  /// --lehrer-lauf), not part of the recipe.
  bool distill = false;
  ExpertBcConfig bc;
};

/// Every kind of task a training can run: its name ("jump", "stand") or the prefix of a task that
/// carries its own description ("scenario:", "motion:"), how it is made, and what the trainer's
/// probe runs of it (kennung.h): a few tasks of this kind that touch everything it can do. A new
/// kind of task goes here, and with it into the probe.
struct TaskKind {
  const char* name;
  bool takes_spec;  // the name is a prefix, the rest of the task's name is its description
  std::unique_ptr<Task> (*make)(const std::string& spec);
  std::vector<std::string> probe;  // whole task names, as make_task takes them
};
const std::vector<TaskKind>& task_kinds();
/// The task named `name` (a kind of task_kinds(), with its description); nullptr for anything else.
std::unique_ptr<Task> make_task(const std::string& name);
/// The recipe's task (with its demonstration's imitation reward when it has one).
std::unique_ptr<Task> make_task(const Recipe& recipe);
/// The recipe for `task` (its defaults; callers may change them).
Recipe recipe_for(const std::string& task);
/// Environment number `index` of a run seeded with `seed`: its seed depends on (seed, index) only.
std::unique_ptr<DuckEnv> make_env(const Recipe& recipe, u64 seed, i32 index);
/// A training's environment: make_env, with the recipe's share of clean episodes (Recipe::clean_share). The checks
/// and the trainer's probes of the clean robot use make_env.
std::unique_ptr<DuckEnv> make_training_env(const Recipe& recipe, u64 seed, i32 index);
/// Before iteration `iteration`: the task's curricula and the shoves.
void prepare_env(DuckEnv& env, const Recipe& recipe, i32 iteration);
/// A learner for `recipe`, warm-started as it says. nullptr when the warm start is not possible.
std::unique_ptr<Ppo> make_learner(const Recipe& recipe, u64 seed);
/// After imitation: the practice's action noise, the actor waits for the critic (critic_warmup).
void begin_practice(Ppo& learner, const Recipe& recipe);
/// Before each PPO iteration: the actor joins in once the critic has warmed up - after imitation, or
/// (`fresh_critic`) when the learner began as a network without its critic (kern_lehrer --warmstart-von
/// with an .onnx).
void before_learning(Ppo& learner, const Recipe& recipe, bool fresh_critic = false);

/// The recipe's learning settings as text (the trainer's id counts them, kennung.h): PPO, the
/// network's shape, the learning rate, the warm start, imitation and practice, the servo profile.
std::string recipe_text(const Recipe& recipe);

/// Common clean-robot evaluation for native and WASM trainers; empty for stand.
std::string evaluate_training(const Recipe& recipe, Ppo& learner, i32 episodes);

}  // namespace kern::lehrer
