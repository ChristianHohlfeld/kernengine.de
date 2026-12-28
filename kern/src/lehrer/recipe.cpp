// Training recipes (recipe.h).
#include "kern/lehrer/recipe.h"

#include <cstdio>
#include <cstring>

#include "kern/game/walker.h"
#include "kern/game/walker_policy.h"

namespace kern::lehrer {

f32 Recipe::push_scale(i32 iteration) const {
  if (!push_ramp) return 1.0f;
  return iteration < 300 ? 0.0f : iteration < 500 ? 0.27f : 1.0f;
}

const std::vector<TaskKind>& task_kinds() {
  static const std::vector<TaskKind> kinds = {
      {"jump", false, [](const std::string&) { return make_jump_task(); }, {"jump"}},
      {"stand", false, [](const std::string&) { return make_stand_task(); }, {"stand"}},
      {"velocity", false, [](const std::string&) { return make_velocity_task(); }, {"velocity"}},
      {"standup", false, [](const std::string&) { return make_standup_task(); }, {"standup"}},
      {"velstand", false, [](const std::string&) { return make_velstand_task(); }, {"velstand"}},
      // The probe's scenarios: every reward term weighed, two waypoints (the first where the duck
      // starts, the second ahead of it: progress, waypoint, finish), a box and a ball that rolls.
      {"scenario:", true, [](const std::string& spec) { return make_scenario_task(spec); },
       {"scenario:{\"name\":\"probe\",\"duration\":4,\"commands\":{\"forward\":0.15},\"targetSpeed\":0.1,\"targetHeight\":0.11,"
        "\"rewards\":{\"height\":1,\"speed\":1,\"pose\":1,\"contact\":-2},\"waypoints\":[{\"x\":0,\"y\":0,\"radius\":0.15},"
        "{\"x\":0.2,\"y\":0,\"radius\":0.15}],\"objects\":[{\"kind\":\"box\",\"x\":0.6,\"y\":0.3},"
        "{\"kind\":\"sphere\",\"x\":0.5,\"y\":-0.3,\"dynamic\":true}],\"pose\":[0,0,0.1,0,0,0,0,0,0,0,0,0.1,0,0]}",
        // and standing long enough for the shoves (every 3 to 6 s)
        "scenario:{\"name\":\"probe_long\",\"duration\":8,\"rewards\":{\"upright\":2,\"height\":1}}"}},
      // The probe's motion: a nod with the body lifted and pitched in its middle keyframe.
      {"motion:", true, [](const std::string& spec) { return make_motion_task(spec); },
       {"motion:{\"duration\":1.2,\"frames\":[{\"time\":0,\"joints\":[0,0,0,0,0,0,0,0,0,0,0,0,0,0],\"lift\":0,\"pitch\":0},"
        "{\"time\":0.6,\"joints\":[0,0,-0.3,0.5,-0.2,0.4,0.3,0,0,0,0,-0.3,0.5,-0.2],\"lift\":-0.01,\"pitch\":0.1},"
        "{\"time\":1.2,\"joints\":[0,0,0,0,0,0,0,0,0,0,0,0,0,0],\"lift\":0,\"pitch\":0}]}"}},
  };
  return kinds;
}

std::unique_ptr<Task> make_task(const std::string& name) {
  for (const TaskKind& k : task_kinds()) {
    const std::size_t n = std::strlen(k.name);
    if (k.takes_spec ? name.compare(0, n, k.name) == 0 : name == k.name) return k.make(k.takes_spec ? name.substr(n) : std::string());
  }
  return nullptr;
}

std::unique_ptr<Task> make_task(const Recipe& recipe) {
  if (recipe.task == "jump" && recipe.imitate && recipe.imitate_reward > 0) return make_jump_task(&recipe.demo, recipe.imitate_reward);
  return make_task(recipe.task);
}

Recipe recipe_for(const std::string& task) {
  Recipe r;
  r.task = task;
  r.substeps = game::kWalkerSubsteps;
  r.ppo.critic_hidden = {256, 128};
  // What a level teaches its duck is played by that duck, simulated or real: the built one (game::kBuiltDuck). Pollen's
  // recipes stay on his robot unless --profil names another, as the reference comparison has them.
  if (task.compare(0, 7, "motion:") == 0 || task.compare(0, 9, "scenario:") == 0) r.servo = game::built_duck_profile();
  if (task.compare(0, 9, "scenario:") == 0) {
    // Pollen-style: begin with standing balance; two goal-vector command inputs are fresh.
    r.warm_start = "velstand";
    r.ppo.init_std = 0.25f;
    r.ppo.learning_rate = 1e-4f;
    r.ppo.steps_per_env = 48;
    r.ppo.entropy_coef = 0.005f;
  }
  if (task == "velocity") {
    // Pollen's MicroduckRlCfg: from scratch, actor and critic 512/256/128, PpoConfig's defaults
    // (init_std 1, 24 steps per env, lr 1e-3 adaptive, ...); the shoves from the first iteration.
    r.ppo.critic_hidden = {512, 256, 128};
    r.push_ramp = false;
  }
  if (task == "standup") {
    // Pollen's MicroduckStandUpRlCfg: as the velocity recipe's learner (from scratch, 512/256/128,
    // PpoConfig's defaults); the shoves by the task's own curriculum (none, +-0.08, +-0.3 m/s).
    r.ppo.critic_hidden = {512, 256, 128};
    r.push_ramp = false;
  }
  if (task == "velstand") {
    // Pollen's MicroduckVelStandRlCfg (microduck_velstand_env_cfg.py at b02fdea): the velocity recipe's
    // learner (512/256/128 both, PpoConfig's defaults) with PpoWithExpertBc - distill.py's
    // default_bc_cfg() and the cfg's overrides: coef 1.0 (EXPERT_BC_COEF), the stand expert above 35
    // degrees (EXPERT_BC_GATE_TILT_DEG), the walk anchor below 25 at coef 1.0, body routing on the
    // body command's columns 55..60 (ENABLE_BODY_CONTROL), the joint-masked teacher above 75 degrees
    // on columns 6..47 (ENABLE_JOINT_MASKED_TEACHER), the anchor's yaw remap (ENABLE_ANCHOR_YAW_REMAP);
    // lr 3e-4, 5 epochs x 4 minibatches of at least 512 rows, at least 64 fallen frames. It starts as
    // the walk (a warm start from a learner: kern_lehrer --warmstart-von), its count from 0.
    r.ppo.critic_hidden = {512, 256, 128};
    r.push_ramp = false;
    r.distill = true;
    r.bc.body = 55;
    for (i32 k = 6; k < 48; ++k) r.bc.expert_mask_cols.push_back(k);
    r.bc.expert_mask_tilt_deg = 75.0f;
    r.bc.yaw_lin = {0.0f, 0.1f, 0.2f, 0.3f, 0.4f};
    r.bc.yaw_targets = {0.1f, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f, 0.7f, 0.8f, 0.9f, 1.0f};
    r.bc.yaw_pos = {{0.75f, 0.89f, 1.00f, 1.06f, 1.11f, 1.17f, 1.25f, 1.38f, 1.67f, 1.95f},
                    {0.80f, 0.85f, 0.89f, 0.94f, 0.99f, 1.12f, 1.27f, 1.39f, 1.67f, 1.87f},
                    {0.28f, 0.45f, 0.55f, 0.68f, 0.86f, 1.06f, 1.26f, 1.44f, 1.55f, 1.85f},
                    {0.21f, 0.32f, 0.47f, 0.68f, 0.86f, 1.05f, 1.23f, 1.39f, 1.51f, 1.77f},
                    {0.19f, 0.39f, 0.62f, 0.72f, 0.82f, 0.97f, 1.25f, 1.37f, 1.51f, 1.72f}};
    r.bc.yaw_neg = {{0.90f, 1.01f, 1.07f, 1.13f, 1.19f, 1.31f, 1.46f, 1.70f, 1.94f, 2.16f},
                    {0.71f, 0.81f, 0.89f, 0.96f, 1.08f, 1.29f, 1.49f, 1.67f, 1.88f, 2.08f},
                    {0.25f, 0.49f, 0.67f, 0.80f, 1.04f, 1.17f, 1.41f, 1.58f, 1.81f, 1.90f},
                    {0.23f, 0.38f, 0.60f, 0.77f, 0.92f, 1.10f, 1.33f, 1.49f, 1.62f, 1.83f},
                    {0.17f, 0.30f, 0.44f, 0.64f, 0.85f, 1.02f, 1.15f, 1.42f, 1.60f, 1.73f}};
  }
  if (task.compare(0, 7, "motion:") == 0) {
    r.warm_start = "velstand";
    r.ppo.init_std = 0.12f;
    r.ppo.learning_rate = 1e-4f;
    r.ppo.entropy_coef = 0.001f;
    r.ppo.steps_per_env = 48;
  }
  if (task == "jump") {
    // From velstand's balance (warm start); imitation of the built-in demonstration (vorbild.h),
    // then practice: small action noise, a careful learning rate, the demonstration's reward.
    r.warm_start = "velstand";
    r.ppo.init_std = 0.3f;
    r.ppo.entropy_coef = 0.005f;
    r.ppo.steps_per_env = 48;
    r.ppo.learning_rate = 1e-4f;
    r.imitate = true;
    r.demo = builtin_jump_demo();
    r.imitation_rounds = 8;
    r.imitation_episodes = 96;
    r.practice_std = 0.1f;
    r.imitate_reward = 10;
  }
  return r;
}

std::unique_ptr<DuckEnv> make_env(const Recipe& recipe, u64 seed, i32 index) {
  auto env = std::make_unique<DuckEnv>(make_task(recipe), seed * 1000003ull + static_cast<u64>(index), recipe.substeps);
  env->servo = recipe.servo;
  return env;
}

std::unique_ptr<DuckEnv> make_training_env(const Recipe& recipe, u64 seed, i32 index) {
  auto env = make_env(recipe, seed, index);
  env->clean_share = recipe.clean_share;
  return env;
}

void prepare_env(DuckEnv& env, const Recipe& recipe, i32 iteration) {
  const i32 stage = iteration + recipe.curriculum_start;
  env.task().progress(stage);
  env.set_training_progress(stage);
  env.push_scale = recipe.push_scale(iteration);
}

std::unique_ptr<Ppo> make_learner(const Recipe& recipe, u64 seed) {
  DuckEnv probe(make_task(recipe), 1, recipe.substeps);
  PpoConfig cfg = recipe.ppo;
  cfg.seed = seed;
  auto ppo = std::make_unique<Ppo>(cfg, probe.obs_size(), probe.critic_size(), probe.action_size());
  if (recipe.warm_start == "velstand") {
    auto w = game::walker_policy("velstand.onnx");
    if (!w || !ppo->warm_start(w->dims, w->weights, w->biases, w->mean, w->div, {game::kJumpPhaseSlot, game::kJumpPhaseSlot + 1})) return nullptr;
  }
  // Behaviour cloning from the user's keyframes: PPO alone rarely discovers
  // a deliberate head/whole-body gesture through random exploration.
  if (recipe.task.compare(0, 7, "motion:") == 0) {
    std::vector<f32> obs, target;
    for (i32 n = 0; n < 4; ++n) {
      std::unique_ptr<DuckEnv> env = make_env(recipe, seed, 10000 + n);
      env->task().randomize = n == 3;
      env->reset();
      const i32 steps = static_cast<i32>(env->task().episode_seconds() / kControlDt);
      for (i32 t = 0; t < steps; ++t) {
        f32 label[kActions] = {};
        if (!env->task().reference_action(env->steps(), label)) break;
        obs.insert(obs.end(), env->observation(), env->observation() + kObs);
        target.insert(target.end(), label, label + kActions);
        const Env::Step next = env->step(label);
        if (next.terminal || next.timeout) env->reset();
      }
    }
    if (!obs.empty()) ppo->imitate(obs, target, 8, 128, 7e-4f, seed + 42);
  }
  return ppo;
}

std::string recipe_text(const Recipe& r) {
  std::string out;
  char line[256];
  auto dims = [](const std::vector<i32>& v) {
    std::string s;
    for (i32 d : v) s += (s.empty() ? "" : ",") + std::to_string(d);
    return s;
  };
  const PpoConfig& p = r.ppo;
  // (%a: every bit of a number, as the learner gets it)
  std::snprintf(line, sizeof line, "ppo actor %s critic %s", dims(p.actor_hidden).c_str(), dims(p.critic_hidden).c_str());
  out += line;
  std::snprintf(line, sizeof line, " init_std %a steps %d epochs %d minibatches %d clip %a gamma %a lam %a", p.init_std, p.steps_per_env, p.epochs,
                p.minibatches, p.clip, p.gamma, p.lam);
  out += line;
  std::snprintf(line, sizeof line, " value %a entropy %a lr %a kl %a grad %a adaptive %d clipped %d frozen_normalizer %d", p.value_coef, p.entropy_coef,
                p.learning_rate, p.desired_kl, p.max_grad_norm, p.adaptive_lr ? 1 : 0, p.clipped_value_loss ? 1 : 0, p.freeze_actor_normalizer ? 1 : 0);
  out += line;
  std::snprintf(line, sizeof line, " | warm %s substeps %d imitate %d rounds %d episodes %d practice_std %a imitate_reward %a critic_warmup %d", r.warm_start.c_str(),
                r.substeps, r.imitate ? 1 : 0, r.imitation_rounds, r.imitation_episodes, r.practice_std, r.imitate_reward, r.critic_warmup);
  out += line;
  for (i32 it : {0, 300, 499, 500, 1000}) {
    std::snprintf(line, sizeof line, " push@%d %a", it, r.push_scale(it));
    out += line;
  }
  if (r.clean_share > 0) {   // (a recipe without clean episodes reads as before)
    std::snprintf(line, sizeof line, " clean %a", r.clean_share);
    out += line;
  }
  // (the profile as its file has it, on one line)
  std::string servo;
  for (char c : game::to_json(r.servo)) {
    if (c == '\n') continue;
    if (c == ' ' && !servo.empty() && servo.back() == ' ') continue;
    servo += c;
  }
  out += " | servo " + servo;
  if (r.distill) {
    // (the distillation's settings, as the learner gets them: Pollen's velstand)
    const ExpertBcConfig& b = r.bc;
    std::snprintf(line, sizeof line, " | distill coef %a anchor %a gate %a anchor_gate %a min %d gravity %d twist %d body %d mask_tilt %a lr %a epochs %d mb %d min_mb %d",
                  b.coef, b.anchor_coef, b.gate_tilt_deg, b.anchor_tilt_deg, b.min_samples, b.gravity, b.twist, b.body, b.expert_mask_tilt_deg,
                  b.pass.learning_rate, b.pass.epochs, b.pass.minibatches, b.pass.min_minibatch);
    out += line;
    auto list = [&](const char* name, const auto& v) {
      out += std::string(" ") + name;
      for (auto x : v) {
        std::snprintf(line, sizeof line, " %a", static_cast<f64>(x));
        out += line;
      }
    };
    list("active", b.body_active_axes);
    list("no_teacher", b.body_no_teacher_axes);
    list("mask", b.expert_mask_cols);
    list("yaw_lin", b.yaw_lin);
    list("yaw_targets", b.yaw_targets);
    for (const auto& row : b.yaw_pos) list("yaw_pos", row);
    for (const auto& row : b.yaw_neg) list("yaw_neg", row);
  }
  return out;
}

void begin_practice(Ppo& learner, const Recipe& recipe) {
  learner.set_stddev(recipe.practice_std);
  learner.set_actor_frozen(learner.iteration() < recipe.critic_warmup);
}

void before_learning(Ppo& learner, const Recipe& recipe, bool fresh_critic) {
  learner.set_actor_frozen((recipe.imitate || fresh_critic) && learner.iteration() < recipe.critic_warmup);
}

}  // namespace kern::lehrer
