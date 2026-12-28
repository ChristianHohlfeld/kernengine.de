// The Lehrer's training run (kern_lehrer --task ...): the learner, its recipe, its checkpoints and its
// network. Everything this file and its header say counts into the trainer's id - the learner's part
// of it (docs/lehrer-mag.md, "Die Kennung des Trainers"); what kern_lehrer does beside training (the
// reference, calibration, the play network's tools) lives in kern_lehrer.cpp and does not.
#pragma once

#include <atomic>
#include <optional>
#include <string>
#include <vector>

#include "kern/game/servo.h"
#include "kern/lehrer/env.h"
#include "kern/lehrer/vorbild.h"

namespace kern::lehrer {

/// What a training is told from the command line (0, -1 or empty: the recipe's, recipe.h).
struct TrainOptions {
  std::string task = "jump", out, log, checkpoint, resume, warm, profile, demo;
  /// --weiter-von: another training's checkpoint (--checkpoint's file, with or without
  /// --full-checkpoint). Its learner - networks, normalisers, action noise, Adam, learning rate and
  /// the iteration it had reached - goes on here, on this training's robot and with fresh ducks: a
  /// change of the robot's numbers (its weight, its battery, what training varies) does not start
  /// the learning from nothing. A learner of other networks (another observation, action or layers)
  /// does not fit: the training says so and begins from scratch. --resume, when given, wins.
  std::string from;
  /// --warmstart-von: Pollen's warm start (MICRODUCK_WARM_START): another task's learner - its
  /// networks, normalisers, action noise and Adam, as --weiter-von takes them - with its count set to
  /// 0, so that this task's own curricula run from their start (the velstand recipe begins as the
  /// walking teacher). A network alone (.onnx) gives the actor and its normaliser; the critic and Adam
  /// begin fresh then.
  std::string warm_from;
  /// --lehrer-stand, --lehrer-lauf: the two frozen teachers of a recipe that imitates (distill.h,
  /// velstand): the stand-up network (Pollen's alpha_stand: the expert on fallen frames) and the
  /// walking network (alpha_walking: the anchor on upright ones), as .onnx files for this robot.
  std::string stand_teacher, walk_teacher;
  bool progress_json = false, full_checkpoint = false;
  i32 rounds = 0, round_episodes = 0, keep_every = 0;
  f32 practice_std = 0, imitate_reward = -1;
  f32 robot_mass = 0;   // --masse: the built robot's weight, weighed (kg; 0: what the profile says it may weigh)
  f32 robot_head = 0;   // --kopf: what of it the head is, with neck and beak (kg; 0: not measured; servo.h: robot_head)
  std::optional<f32> head_forward, head_up;   // --kopf-vor, --kopf-hoch: where the head's centre of mass is against the model's (given in mm, kept in m); not given: the profile's
  f32 robot_toes = 0;   // --zehen: what of it stands on the front ends of its soles (kg; 0: not measured; servo.h: robot_toes)
  i32 envs = 0, threads = 0, iterations = 600, steps = 0, save_every = 25;
  i32 substeps = 0, eval_every = 10, stop_after_jump = 0;
  i32 curriculum_start = 0;   // --lehrplan-ab (Recipe::curriculum_start)
  f32 clean_share = -1;       // --sauber-anteil (Recipe::clean_share; -1: the recipe's)
  f32 init_std = 0, learning_rate = 0, entropy = -1;
  std::vector<i32> critic, actor;
  i32 epochs = 0, minibatches = 0, adaptive = -1;
  f32 kl = 0;
  u64 seed = 1;
};

/// Trains `o.task` into `o.out` (and `o.checkpoint`); `stop` asks it to save and end. Returns the exit code.
int train(TrainOptions o, const std::atomic<bool>& stop);

/// Writes durably (a temporary file, fsync, rename, fsync of the directory).
bool write_file(const std::string& path, const std::vector<u8>& bytes);
std::vector<u8> read_file(const std::string& path);
void act_ppo(void* user, const f32* o, f32* a);
/// The servo profile in `path` (empty: the XL330's; "xl330", "hd1910": one Kern knows by name).
/// `robot_mass` > 0: the built robot's weight, weighed (kg; --masse) - nothing is drawn for it then. `robot_toes` > 0: what of
/// it stands on the front ends of its soles (kg; --zehen): where its centre of mass is.
bool load_profile(const std::string& path, game::ServoProfile& p, f32 robot_mass = 0, f32 robot_toes = 0, f32 robot_head = 0,
                  std::optional<f32> head_forward = {}, std::optional<f32> head_up = {});
/// "builtin" or a demonstration file.
bool load_demo(const std::string& name, JumpDemo& d);
void print_report(const char* what, const JumpReport& r);

}  // namespace kern::lehrer
