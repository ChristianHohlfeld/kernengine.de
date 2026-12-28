// The behaviour probe of the trainer's id (kennung.h).
#include "kern/lehrer/kennung.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>
#if !defined(__wasi__)
#include <thread>
#endif

#include "kern/game/servo.h"
#include "kern/game/walker_policy.h"
#include "kern/lehrer/env.h"
#include "kern/lehrer/recipe.h"
#include "kern/lehrer/vorbild.h"

namespace kern::lehrer {
namespace {

struct Hash {
  u64 h = 1469598103934665603ull;
  void bytes(const void* data, std::size_t n) {
    const u8* p = static_cast<const u8*>(data);
    for (std::size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 1099511628211ull;  // FNV-1a
  }
  template <class T>
  void value(const T& v) { bytes(&v, sizeof v); }
  void flag(bool b) { const u8 v = b ? 1 : 0; bytes(&v, 1); }
  void text(const std::string& s) { bytes(s.data(), s.size()); flag(false); }
};

// What the robot did in the tick: the state, both observations, the reward, every term.
void mix_tick(Hash& h, const DuckEnv& env, const Env::Step& s) {
  const auto& p = env.probe();
  h.value(p.position); h.value(p.rotation); h.value(p.velocity); h.value(p.spin); h.value(p.gravity);
  h.bytes(p.joint, sizeof p.joint); h.bytes(p.joint_speed, sizeof p.joint_speed); h.bytes(p.play, sizeof p.play);
  h.bytes(p.foot_height, sizeof p.foot_height);
  h.flag(p.foot_contact[0]); h.flag(p.foot_contact[1]); h.flag(p.self_contact); h.flag(p.body_contact);
  h.bytes(env.observation(), sizeof(f32) * static_cast<std::size_t>(env.obs_size()));
  h.bytes(env.critic(), sizeof(f32) * static_cast<std::size_t>(env.critic_size()));
  h.value(s.reward); h.flag(s.terminal); h.flag(s.timeout);
  for (const auto& t : const_cast<DuckEnv&>(env).task().terms) { h.text(t.first); h.value(t.second); }
}

// Who acts in an episode: Pollen's walking network (it stands and walks), the network with noise,
// the task's own reference (a motion's keyframes, the jump's demonstration), wild actions (it falls),
// or legs turned in against each other, one way and the other (its parts touch: self collision).
enum class Actor { network, noisy, reference, wild, cross_in, cross_out };

struct ProbeTask {
  std::string label, kind, task;  // kind: the TaskKind's name (a kind's terms count over all its probe tasks)
  bool imitate = true;        // the jump: with its demonstration's teacher (the recipe's), or without
  bool spread_servos = false; // servos that differ in every quantity a profile can spread
  std::string servo = {};     // the robot's servos by name (game::servo_profile_named; "": the recipe's)
};

struct Result {
  std::string line;
  u64 hash = 0;
  bool replay_ok = true;
  Ledger ledger;
};

Result run_probe_task(const ProbeTask& pt) {
  Result out;
  Ledger& led = out.ledger;
  led.task = pt.kind;
  ledger() = &led;
  Recipe recipe = recipe_for(pt.task);
  if (!pt.imitate) { recipe.imitate = false; recipe.imitate_reward = 0; }
  if (!pt.servo.empty()) game::servo_profile_named(pt.servo, recipe.servo);
  if (pt.spread_servos) {
    recipe.servo.robot_head = 0.28f;   // (and a head not measured yet: robot_head_spread, robot_head_place)
    recipe.servo.robot_head_spread = 0.03f;
    recipe.servo.robot_head_place = 0.01f;
    recipe.servo.sensor_delay_max = 0.04f;     // (and its readings late and filtered: sensor_delay_max, sensor_filter)
    recipe.servo.sensor_filter = 1;
    recipe.servo.spread_stiffness = recipe.servo.spread_damping = recipe.servo.spread_torque = 0.1f;
  }
  const auto net = game::walker_policy("velstand.onnx");
  // Pollen's network as it stands: the command slots empty (a task's own slots - the jump's phase,
  // a scenario's waypoint - would read to it as a command to walk off).
  auto stand = [&](const f32* observation, f32* action) {
    f32 o[kObs];
    std::memcpy(o, observation, sizeof o);
    if (!(pt.task.compare(0, 9, "scenario:") == 0))
      for (i32 i = 48; i < kObs; ++i) o[i] = 0;
    net->run(o, action);
  };
  std::unique_ptr<JumpTeacher> teacher;
  if (pt.task == "jump") teacher = std::make_unique<JumpTeacher>(recipe.demo);
  Hash h;
  h.text(pt.label);
  Rng wild(0x5eed0001);
  i32 episodes = 0, ticks = 0, falls = 0, timeouts = 0, touches = 0;
  // Two ducks: the clean one (evaluation, the motion's imitation data) and the randomised one (training).
  for (i32 randomized = 0; randomized < 2; ++randomized) {
    std::unique_ptr<DuckEnv> env = make_env(recipe, 7, randomized);
    env->task().randomize = randomized == 1;
    // The curricula (Task::progress, the shoves): at the start, half way, in full - and a longer
    // curriculum (Task::curriculum_end) every 500 iterations to its end, so its late stages are drawn too.
    std::vector<i32> iterations = {0, 400, 1000};
    for (i32 it = 1500; it <= env->task().curriculum_end(); it += 500) iterations.push_back(it);
    if (iterations.back() < env->task().curriculum_end()) iterations.push_back(env->task().curriculum_end());  // (its last stage)
    for (i32 iteration : iterations) {
      prepare_env(*env, recipe, iteration);
      for (Actor actor : {Actor::network, Actor::reference, Actor::noisy, Actor::wild, Actor::cross_in, Actor::cross_out}) {
        if (randomized == 0 && iteration > 0 && actor != Actor::network) continue;  // (the clean robot: a sample)
        env->reset();
        if (teacher) teacher->reset();
        ++episodes;
        for (;;) {
          f32 a[kActions] = {};
          const i32 step = env->steps();
          if (actor == Actor::reference && teacher) {
            teacher->act(env->critic(), env->probe(), step, a);
          } else if (actor == Actor::reference && env->task().reference_action(step, a)) {
          } else {
            stand(env->observation(), a);
          }
          if (actor == Actor::noisy)
            for (f32& x : a) x += 0.15f * wild.normal();
          if (actor == Actor::wild)
            for (f32& x : a) x = wild.uniform(-1.2f, 1.2f);
          if (actor == Actor::cross_in || actor == Actor::cross_out) {
            // the hips turned and rolled toward the other leg (left 0, 1; right 9, 10), the knees bent -
            // fast and far: with velstand v7 a slow, small crossing let the jump end before the legs
            // met under one of the randomisation's draws (the gyro's noise 0.031: no self contact in
            // the jump's probe, its term never gave anything, no id)
            const f32 in = actor == Actor::cross_in ? 1.0f : -1.0f, ramp = clamp(static_cast<f32>(step) / 10.0f, 0.0f, 1.0f);
            a[0] += ramp * in * 0.9f; a[9] -= ramp * in * 0.9f;
            a[1] += ramp * in * 0.8f; a[10] -= ramp * in * 0.8f;
            a[3] += ramp * 0.4f; a[12] += ramp * 0.4f;
          }
          if (env->probe().self_contact) ++touches;
          const Env::Step s = env->step(a);
          ++ticks;
          mix_tick(h, *env, s);
          if (s.terminal) { ++falls; break; }
          if (s.timeout) { ++timeouts; break; }
        }
      }
    }
  }
  // The starts a training draws at the curricula's end, beyond the few the episodes above begin with:
  // a start of a rare kind (velstand's at any orientation: one reset in nine) is drawn too. Only the
  // draws count (the ledger); nothing of them goes into the hash.
  {
    std::unique_ptr<DuckEnv> env = make_env(recipe, 13, 1);
    env->task().randomize = true;
    prepare_env(*env, recipe, env->task().curriculum_end());
    for (i32 k = 0; k < 64; ++k) env->reset();
  }
  // A training with clean episodes (Recipe::clean_share): which episodes are the clean robot is drawn at each reset, and
  // one of them is played - into the hash.
  {
    Recipe clean = recipe;
    clean.clean_share = 0.5f;
    std::unique_ptr<DuckEnv> env = make_training_env(clean, 17, 1);
    env->task().randomize = true;
    prepare_env(*env, clean, env->task().curriculum_end());
    f32 act[kActions];
    for (i32 k = 0; k < 16; ++k) {
      env->reset();
      h.flag(env->task().randomize);
    }
    for (i32 t = 0; t < 25; ++t) {
      stand(env->observation(), act);
      const Env::Step s = env->step(act);
      mix_tick(h, *env, s);
      if (s.terminal || s.timeout) break;
    }
  }
  // An episode saved in the middle and replayed, as continuing a checkpoint does it: the second of its duck, so that
  // what a task carries over a reset is in it (Task::carried), at the curricula's end, where every term has its weight
  // (mag, 16.12.2026: joint_torque_rate_l2 carries the torques before; from iteration 3000 a stand-up checkpoint did
  // not continue).
  {
    std::unique_ptr<DuckEnv> a = make_env(recipe, 11, 0), b = make_env(recipe, 11, 0);
    prepare_env(*a, recipe, std::max<i32>(400, a->task().curriculum_end()));
    a->enable_checkpoint();
    f32 act[kActions];
    bool ended = false;
    // The second is staggered, as a training's first episode is (Env::stagger): its shortened length is saved and
    // replayed too. One that the draw ends within these ticks is begun again (an ended episode is never saved).
    for (i32 episode = 0, tries = 0; episode < 2; ++episode) {
      a->reset();
      if (episode == 1) a->stagger();
      ended = false;
      for (i32 t = 0; t < 25 && !ended; ++t) {
        stand(a->observation(), act);
        const Env::Step r = a->step(act);
        ended = r.terminal || r.timeout;
      }
      if (episode == 1 && ended && ++tries < 16) --episode;
    }
    const std::vector<u8> saved = a->save_episode();
    // (an episode that has ended is never saved: training resets it first)
    out.replay_ok = !ended && !saved.empty() && b->load_episode(saved.data(), saved.size());
    for (i32 t = 0; t < 20 && out.replay_ok; ++t) {
      stand(a->observation(), act);
      const Env::Step sa = a->step(act), sb = b->step(act);
      out.replay_ok = std::memcmp(a->observation(), b->observation(), sizeof(f32) * kObs) == 0 &&
                      std::memcmp(a->critic(), b->critic(), sizeof(f32) * static_cast<std::size_t>(a->critic_size())) == 0 &&
                      std::memcmp(&sa.reward, &sb.reward, sizeof sa.reward) == 0 && sa.terminal == sb.terminal;
      mix_tick(h, *a, sa);
      if (sa.terminal || sa.timeout) break;
    }
    h.flag(out.replay_ok);
  }
  ledger() = nullptr;
  out.hash = h.h;
  char line[200];
  std::snprintf(line, sizeof line, "probe %s episodes %d ticks %d falls %d timeouts %d self_contact %d hash %016llx", pt.label.c_str(), episodes, ticks, falls,
                timeouts, touches, static_cast<unsigned long long>(h.h));
  out.line = line;
  return out;
}

}  // namespace

BehaviourProbe behaviour_probe(i32 threads) {
  // Every kind of task with its probe tasks; the jump also without its teacher (the recipe's
  // other way), standing once with servos that differ in every quantity a profile can spread, and
  // walking once on every other servo a training can name (kern_lehrer --profil, mag's standing
  // order): what such a training computes is part of the id too.
  std::vector<ProbeTask> tasks;
  std::vector<std::string> kinds_run;
  for (const TaskKind& k : task_kinds()) {
    for (std::size_t i = 0; i < k.probe.size(); ++i) {
      std::string label = k.name;
      if (!label.empty() && label.back() == ':') label.pop_back();
      if (k.probe.size() > 1) label += std::to_string(i + 1);
      tasks.push_back({label, k.name, k.probe[i]});
      if (make_task(k.probe[i])) kinds_run.push_back(k.name);
    }
  }
  tasks.push_back({"jump_without_teacher", "jump", "jump", false});
  tasks.push_back({"stand_spread_servos", "stand", "stand", true, true});
  tasks.push_back({"velocity_hd1910", "velocity", "velocity", true, false, "hd1910"});

  std::vector<Result> results(tasks.size());
  const i32 n = static_cast<i32>(tasks.size());
#if defined(__wasi__)  // (one thread: the result is the same)
  (void)threads;
  for (i32 i = 0; i < n; ++i) results[static_cast<std::size_t>(i)] = run_probe_task(tasks[static_cast<std::size_t>(i)]);
#else
  const i32 workers = threads > 0 ? threads : n;
  std::vector<std::thread> pool;
  for (i32 w = 0; w < workers; ++w)
    pool.emplace_back([&, w] {
      for (i32 i = w; i < n; i += workers) results[static_cast<std::size_t>(i)] = run_probe_task(tasks[static_cast<std::size_t>(i)]);
    });
  for (std::thread& t : pool) t.join();
#endif

  BehaviourProbe out;
  Hash all;
  std::map<std::string, i32> varied, given;
  std::set<std::string> declared, undeclared;
  out.replay_ok = true;
  for (const Result& r : results) {
    out.lines.push_back(r.line);
    all.value(r.hash);
    out.replay_ok = out.replay_ok && r.replay_ok;
    for (const auto& [k, v] : r.ledger.varied) varied[k] += v;
    declared.insert(r.ledger.declared.begin(), r.ledger.declared.end());
    for (const auto& [k, v] : r.ledger.given) given[k] += v;
    undeclared.insert(r.ledger.undeclared.begin(), r.ledger.undeclared.end());
  }
  out.hash = all.h;
  for (const TaskKind& k : task_kinds()) {
    bool ran = false;
    for (const std::string& name : kinds_run) ran = ran || name == k.name;
    if (!ran) out.missing.push_back(std::string("task kind not run: ") + k.name);
  }
  for (const char* q : varied_quantities())
    if (!varied.count(q)) out.missing.push_back(std::string("randomised quantity never drawn from a range: ") + q);
  for (const std::string& t : declared)
    if (!given.count(t)) out.missing.push_back("reward term never gave anything: " + t);
  for (const std::string& t : undeclared) out.missing.push_back("reward term given but not declared (Task::reward_terms): " + t);
  std::vector<std::pair<i32, std::string>> counts;
  for (const char* q : varied_quantities()) counts.push_back({varied.count(q) ? varied[q] : 0, std::string("drawn ") + q});
  for (const std::string& t : declared) counts.push_back({given.count(t) ? given[t] : 0, "term " + t});
  std::sort(counts.begin(), counts.end());
  for (const auto& [n, what] : counts) out.margins.push_back(std::to_string(n) + " x " + what);
  if (!out.replay_ok) out.missing.push_back("a saved episode did not replay bit for bit (DuckEnv::save_episode / load_episode)");
  return out;
}

}  // namespace kern::lehrer
