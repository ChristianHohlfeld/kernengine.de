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

void prepare_env(DuckEnv& env, const Recipe& recipe, i32 iteration) {
  env.task().progress(iteration);
  env.set_training_progress(iteration);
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
  // (the profile as its file has it, on one line)
  std::string servo;
  for (char c : game::to_json(r.servo)) {
    if (c == '\n') continue;
    if (c == ' ' && !servo.empty() && servo.back() == ' ') continue;
    servo += c;
  }
  out += " | servo " + servo;
  return out;
}

void begin_practice(Ppo& learner, const Recipe& recipe) {
  learner.set_stddev(recipe.practice_std);
  learner.set_actor_frozen(learner.iteration() < recipe.critic_warmup);
}

void before_learning(Ppo& learner, const Recipe& recipe) {
  learner.set_actor_frozen(recipe.imitate && learner.iteration() < recipe.critic_warmup);
}

}  // namespace kern::lehrer
