// The Lehrer's training run (lehrer_train.h).
#include "lehrer_train.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <thread>
#if defined(__unix__) || defined(__APPLE__)
#include <unistd.h>
#include <fcntl.h>
#endif

#include "kern/core/json.h"
#include "kern/game/walker.h"
#include "kern/lehrer/backend.h"
#include "kern/lehrer/checkpoint.h"
#include "kern/lehrer/distill.h"
#include "kern/lehrer/hip_dense.h"
#include "kern/lehrer/onnx_export.h"
#include "kern/lehrer/ppo.h"
#include "kern/lehrer/recipe.h"

namespace kern::lehrer {

bool write_file(const std::string& path, const std::vector<u8>& bytes) {
  const std::string tmp = path + ".tmp";
  FILE* f = std::fopen(tmp.c_str(), "wb");
  if (!f) return false;
  bool ok = std::fwrite(bytes.data(), 1, bytes.size(), f) == bytes.size() && std::fflush(f)==0;
#if defined(__unix__) || defined(__APPLE__)
  if(ok)ok=::fsync(::fileno(f))==0;
#endif
  if(std::fclose(f)!=0 || !ok || std::rename(tmp.c_str(),path.c_str())!=0)return false;
#if defined(__unix__) || defined(__APPLE__)
  const auto slash=path.find_last_of('/');
  const std::string dir=slash==std::string::npos?".":slash==0?"/":path.substr(0,slash);
  const int fd=::open(dir.c_str(),O_RDONLY);
  if(fd<0)return false;
  const bool durable=::fsync(fd)==0;::close(fd);
  if(!durable)return false;
#endif
  return true;
}

std::vector<u8> read_file(const std::string& path) {
  std::vector<u8> out;
  FILE* f = std::fopen(path.c_str(), "rb");
  if (!f) return out;
  u8 buf[65536];
  std::size_t n;
  while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) out.insert(out.end(), buf, buf + n);
  std::fclose(f);
  return out;
}

void act_ppo(void* user, const f32* o, f32* a) { static_cast<const Ppo*>(user)->act(o, a); }

bool load_profile(const std::string& path, game::ServoProfile& p, f32 robot_mass, f32 robot_toes, f32 robot_head, std::optional<f32> head_forward,
                  std::optional<f32> head_up) {
  p = game::xl330_profile();
  if (!path.empty() && !game::servo_profile_named(path, p)) {  // (a servo Kern knows by name: "xl330", "hd1910" - or a file)
    const std::vector<u8> bytes = read_file(path);
    std::string err;
    if (bytes.empty() || !game::servo_profile_from_json(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()), p, &err)) {
      std::fprintf(stderr, "cannot read the profile %s: %s\n", path.c_str(), err.c_str());
      return false;
    }
  }
  if (robot_mass > 0) {
    // (a robot of 0.3 to 2 kg: a typing slip - grams for kilograms - would train a robot that is not there)
    if (robot_mass < 0.3f || robot_mass > 2.0f) {
      std::fprintf(stderr, "--masse: the built robot's weight in kg (the Micro Duck: about 0.74 to 0.85), not %g\n", static_cast<double>(robot_mass));
      return false;
    }
    p.robot_mass = robot_mass;
  }
  if (robot_head > 0) {
    p.robot_head = robot_head;
    std::string why;
    if (!game::duck_head_fits(p, &why)) {
      std::fprintf(stderr, "--kopf: %s\n", why.c_str());
      return false;
    }
  }
  if (std::fabs(head_forward.value_or(0)) > 0.06f || std::fabs(head_up.value_or(0)) > 0.06f) {
    std::fprintf(stderr, "--kopf-vor, --kopf-hoch: millimetres from the model's head, at most 60\n");
    return false;
  }
  if (head_forward) p.robot_head_forward = *head_forward;   // (not given: where the profile has it)
  if (head_up) p.robot_head_up = *head_up;
  if (robot_toes > 0) {
    p.robot_toes = robot_toes;
    std::string why;
    if (!game::duck_balance_fits(p, &why)) {
      std::fprintf(stderr, "--zehen: %s\n", why.c_str());
      return false;
    }
  }
  return true;
}

bool load_demo(const std::string& name, JumpDemo& d) {
  if (name == "builtin") { d = builtin_jump_demo(); return true; }
  const std::vector<u8> bytes = read_file(name);
  std::string err;
  if (bytes.empty() || !jump_demo_from_json(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()), d, &err)) {
    std::fprintf(stderr, "cannot read the demonstration %s: %s\n", name.c_str(), err.c_str());
    return false;
  }
  return true;
}

void print_report(const char* what, const JumpReport& r) {
  std::printf("%s: %d of %d episodes a real jump, trunk in the air %.1f mm above standing (best %.1f), rose %.1f mm, flight %.3f s (best %.3f), "
              "tilt %.0f deg, fell %d\n", what, r.jumps, r.episodes, r.height_mm, r.best_height_mm, r.rise_mm, r.flight_s, r.best_flight_s, r.tilt_deg, r.falls);
}


int train(TrainOptions o, const std::atomic<bool>& stop_requested) {
#ifdef KERN_LEHRER_HIP
  if (!hip_lehrer_check()) return 1;
  std::printf("HIP devices: %d\n", hip_lehrer_devices());
#endif
  const i32 threads = o.threads > 0 ? o.threads : max_of(1, static_cast<i32>(std::thread::hardware_concurrency()));
  if (o.envs <= 0) o.envs = 16 * threads;
  // The task's recipe (recipe.h; the browser trains with the same), then what the command line says.
  Recipe recipe = recipe_for(o.task);
  if (o.steps > 0) recipe.ppo.steps_per_env = o.steps;
  if (o.init_std > 0) recipe.ppo.init_std = o.init_std;
  if (o.learning_rate > 0) recipe.ppo.learning_rate = o.learning_rate;
  if (o.entropy >= 0) recipe.ppo.entropy_coef = o.entropy;
  if (!o.critic.empty()) recipe.ppo.critic_hidden = o.critic;
  if (!o.actor.empty()) recipe.ppo.actor_hidden = o.actor;
  if (o.epochs > 0) recipe.ppo.epochs = o.epochs;
  if (o.minibatches > 0) recipe.ppo.minibatches = o.minibatches;
  if (o.adaptive >= 0) recipe.ppo.adaptive_lr = o.adaptive != 0;
  if (o.kl > 0) recipe.ppo.desired_kl = o.kl;
  if (o.substeps > 0) recipe.substeps = o.substeps;
  if (!o.warm.empty()) recipe.warm_start = o.warm;
  recipe.curriculum_start = o.curriculum_start;
  if (o.clean_share >= 0) recipe.clean_share = o.clean_share;
  if (!load_profile(o.profile, recipe.servo, o.robot_mass, o.robot_toes, o.robot_head, o.head_forward, o.head_up)) return 1;
  if (!o.demo.empty()) {
    if (o.demo == "none") recipe.imitate = false;
    else if (!load_demo(o.demo, recipe.demo)) return 1;
    else recipe.imitate = true;
  }
  if (o.rounds > 0) recipe.imitation_rounds = o.rounds;
  if (o.round_episodes > 0) recipe.imitation_episodes = o.round_episodes;
  if (o.practice_std > 0) recipe.practice_std = o.practice_std;
  if (o.imitate_reward >= 0) recipe.imitate_reward = o.imitate_reward;

  // The compute: this machine's threads, each stepping its own group of ducks (backend.h). The
  // result depends on the number of ducks, not on the number of threads.
  o.envs = max_of(o.envs, threads);
  // Every duck has a world of its own; a duck past Box3D's table would get none and train on nothing.
  if (o.envs > world_capacity()) {
    std::fprintf(stderr, "kern_lehrer: %d ducks, but this build holds at most %d physics worlds (B3_MAX_WORLDS, kern/tools/lehrer.sh)\n",
                 o.envs, world_capacity());
    return 1;
  }
  ThreadBackend backend(
      threads, o.envs, o.seed,
      [&](i32 first, i32 count, u64 seed) {
        std::vector<std::unique_ptr<Env>> v;
        for (i32 i = 0; i < count; ++i) {
          auto env = make_training_env(recipe, seed, first + i);
          if(o.full_checkpoint)env->enable_checkpoint();
          v.push_back(std::move(env));
        }
        return v;
      },
      [&](Env& e, i32 it) { prepare_env(static_cast<DuckEnv&>(e), recipe, it); });
  std::unique_ptr<Ppo> learner = make_learner(recipe, o.seed);
  if (!learner) { std::fprintf(stderr, "cannot warm-start from %s\n", recipe.warm_start.c_str()); return 1; }
  // --weiter-von: the learner of another training, as its checkpoint holds it (lehrer_train.h).
  bool carried = false;
  if (!o.from.empty() && o.resume.empty() && recipe.imitate) {
    // (its first part is the imitation of a demonstration, which a learner from elsewhere has not had)
    std::printf("a task that imitates a demonstration first does not go on from another training: training from scratch\n");
  } else if (!o.from.empty() && o.resume.empty()) {
    const std::vector<u8> bytes = read_file(o.from);
    // (a full checkpoint holds the learner as its first part; a plain one is the learner)
    const u8* part = bytes.data();
    std::size_t part_size = bytes.size();
    std::vector<u8> p;
    u32 magic = 0;
    if (bytes.size() >= 4) std::memcpy(&magic, bytes.data(), 4);
    if (magic == 0x4b4c4e33) {
      checkpoint::Reader r{bytes.data(), bytes.size()};
      i32 iteration = -1;
      if (r.scalar(magic) && r.scalar(iteration) && r.vector(p, bytes.size())) { part = p.data(); part_size = p.size(); }
      else part_size = 0;
    }
    if (part_size >= 8 && learner->load(part, part_size)) {
      if (learner->iteration() >= o.iterations) {
        std::fprintf(stderr, "--weiter-von %s: that training reached iteration %d, this one ends at %d: nothing is left to train (raise --iterations)\n",
                     o.from.c_str(), learner->iteration(), o.iterations);
        return 1;
      }
      carried = true;
      std::printf("going on from %s: its learner at iteration %d (%lld steps), on this robot, with fresh ducks\n", o.from.c_str(), learner->iteration(),
                  static_cast<long long>(learner->total_steps()));
    } else {
      // (a failed load may have touched the learner: a new one)
      std::printf("cannot go on from %s (no checkpoint, or a learner of other networks): training from scratch\n", o.from.c_str());
      learner = make_learner(recipe, o.seed);
      if (!learner) return 1;
    }
  }
  Ppo& ppo = *learner;
  std::unique_ptr<JumpImitation> imitation;
  std::string checkpoint_progress;
  if(recipe.imitate && o.full_checkpoint)imitation=std::make_unique<JumpImitation>(recipe,o.seed);
  auto save_checkpoint=[&](){
    if(o.checkpoint.empty())return true;
    if(!o.full_checkpoint)return write_file(o.checkpoint,ppo.save());
    auto collectors=backend.save();
    if(collectors.empty())return false;
    checkpoint::Writer w;
    w.scalar(u32{0x4b4c4e33});w.scalar(ppo.iteration());
    w.vector(ppo.save());w.vector(collectors);
    w.vector(imitation?imitation->save():std::vector<u8>{});
    // ONNX and the training state come from the same barrier, not separate files.
    w.vector(export_onnx(ppo.actor(),ppo.actor_normalizer(),micro_duck_metadata(o.task, recipe.servo)));
    w.vector(std::vector<u8>(checkpoint_progress.begin(),checkpoint_progress.end()));
    return write_file(o.checkpoint,w.bytes);
  };
  if (!o.resume.empty()) {
    const std::vector<u8> bytes = read_file(o.resume);
    bool loaded=false;
    if(o.full_checkpoint){
      checkpoint::Reader r{bytes.data(),bytes.size()};u32 magic=0;
      std::vector<u8> p,c,i,net,progress;i32 iteration=-1;
      loaded=r.scalar(magic)&&magic==0x4b4c4e33&&r.scalar(iteration)&&iteration>=0&&r.vector(p,bytes.size())&&
        r.vector(c,bytes.size())&&r.vector(i,bytes.size())&&r.vector(net,32*1024*1024)&&!net.empty()&&
        r.vector(progress,65536)&&r.end()&&
        p.size()>=8&&(std::memcmp(p.data(),"KERNPPO2",8)==0||std::memcmp(p.data(),"KERNPPO3",8)==0)&&ppo.load(p.data(),p.size())&&
        ppo.iteration()==iteration&&backend.load(c.data(),c.size())&&(imitation?imitation->load(i.data(),i.size()):i.empty());
      if(loaded)checkpoint_progress.assign(progress.begin(),progress.end());
    }else loaded=!bytes.empty()&&ppo.load(bytes.data(),bytes.size());
    if(!loaded||ppo.iteration()>o.iterations){std::fprintf(stderr,"cannot resume from %s\n",o.resume.c_str());return 1;}
    std::printf("resumed at iteration %d (%lld steps)\n", ppo.iteration(), static_cast<long long>(ppo.total_steps()));
  }
  // --warmstart-von: another task's learner (or network), its count from 0. A network brings no critic:
  // the actor waits for the fresh one (Recipe::critic_warmup) - also when the training resumes, so it is
  // given again then (lehrer_remote.py does).
  bool fresh_critic = false;
  if (!o.warm_from.empty()) {
    const std::vector<u8> bytes = read_file(o.warm_from);
    game::WalkerPolicy net;
    fresh_critic = !bytes.empty() && game::parse_onnx_policy(Span<const u8>(bytes.data(), bytes.size()), net, nullptr);
  }
  if (!o.warm_from.empty() && o.resume.empty() && !carried) {
    const std::vector<u8> bytes = read_file(o.warm_from);
    const u8* part = bytes.data();
    std::size_t part_size = bytes.size();
    std::vector<u8> p;
    u32 magic = 0;
    if (bytes.size() >= 4) std::memcpy(&magic, bytes.data(), 4);
    if (magic == 0x4b4c4e33) {
      checkpoint::Reader r{bytes.data(), bytes.size()};
      i32 iteration = -1;
      if (r.scalar(magic) && r.scalar(iteration) && r.vector(p, bytes.size())) { part = p.data(); part_size = p.size(); }
      else part_size = 0;
    }
    game::WalkerPolicy net;
    std::string err;
    if (part_size >= 8 && std::memcmp(part, "KERNPPO", 7) == 0 && ppo.load(part, part_size)) {
      std::printf("warm start from %s: its learner (iteration %d), counted from 0 here\n", o.warm_from.c_str(), ppo.iteration());
    } else if (!bytes.empty() && game::parse_onnx_policy(Span<const u8>(bytes.data(), bytes.size()), net, &err) &&
               ppo.warm_start(net.dims, net.weights, net.biases, net.mean, net.div, {})) {
      std::printf("warm start from %s: its network and normaliser (the critic and Adam begin fresh; the actor waits %d iterations for the critic)\n",
                  o.warm_from.c_str(), recipe.critic_warmup);
    } else {
      std::fprintf(stderr, "--warmstart-von %s: neither a learner nor a network of this task's shape%s%s\n", o.warm_from.c_str(), err.empty() ? "" : ": ",
                   err.c_str());
      return 1;
    }
    ppo.restart_count();
  }
  // The teachers of a recipe that imitates (distill.h): frozen, given again on every start and resume.
  std::unique_ptr<ExpertDistiller> distiller;
  if (recipe.distill) {
    auto teacher = [&](const std::string& path, const char* flag) -> std::shared_ptr<const game::WalkerPolicy> {
      if (path.empty()) {
        std::fprintf(stderr, "the %s recipe learns from two teachers: %s FILE.onnx is missing\n", recipe.task.c_str(), flag);
        return nullptr;
      }
      auto net = std::make_shared<game::WalkerPolicy>();
      std::string err;
      const std::vector<u8> bytes = read_file(path);
      if (bytes.empty() || !game::parse_onnx_policy(Span<const u8>(bytes.data(), bytes.size()), *net, &err) || net->dims.empty() ||
          net->dims.front() != kObs || net->dims.back() != kActions) {
        std::fprintf(stderr, "%s %s: not a network of the duck (61 in, 14 out)%s%s\n", flag, path.c_str(), err.empty() ? "" : ": ", err.c_str());
        return nullptr;
      }
      return net;
    };
    auto expert = teacher(o.stand_teacher, "--lehrer-stand"), anchor = teacher(o.walk_teacher, "--lehrer-lauf");
    if (!expert || !anchor) return 1;
    distiller = std::make_unique<ExpertDistiller>(recipe.bc, expert, anchor);
    ppo.set_distiller(distiller.get(), recipe.bc.pass);
    std::printf("imitating after each update: %s on fallen frames, %s on upright ones\n", o.stand_teacher.c_str(), o.walk_teacher.c_str());
  }
  if (carried) {
    // (a checkpoint past iteration 0 says where it stands: the service reads it from there)
    json::Value v = json::Value::object();
    v.set("iteration", ppo.iteration()); v.set("steps", static_cast<f64>(ppo.total_steps()));
    v.set("episodes", 0); v.set("meanReturn", 0.0); v.set("meanLength", 0.0); v.set("meanStd", 0.0);
    v.set("collectSeconds", 0.0); v.set("learnSeconds", 0.0); v.set("sps", 0.0); v.set("snapshot", false);
    checkpoint_progress = json::stringify(v);
  }
  if(o.full_checkpoint){
    if(o.resume.empty()&&!save_checkpoint())return 1;
    if(imitation){
      while(imitation->rounds_done()<recipe.imitation_rounds&&!stop_requested){
        imitation->round(ppo,backend.update_parallel(),true);
        if(imitation->rounds_done()==recipe.imitation_rounds)begin_practice(ppo,recipe);
        if(!save_checkpoint())return 1;
      }
    }
    if(!write_file(o.out,export_onnx(ppo.actor(),ppo.actor_normalizer(),micro_duck_metadata(o.task, recipe.servo))))return 1;
  }
  if (!o.full_checkpoint && recipe.imitate && o.resume.empty() && !carried) {
    // Imitate the demonstration first (vorbild.h), then practise with PPO.
    std::printf("imitating the demonstration: %d rounds of %d episodes\n", recipe.imitation_rounds, recipe.imitation_episodes);
    const auto t0 = std::chrono::steady_clock::now();
    const ImitationReport r = imitate_jump(ppo, recipe, o.seed, backend.update_parallel(),
                                           [&](i32 round, const ImitationReport& rr) {
                                             std::printf("  round %d (%.0f s): %d samples, error %.5f | ", round,
                                                         std::chrono::duration<f64>(std::chrono::steady_clock::now() - t0).count(), rr.samples, rr.mse);
                                             print_report("the network", rr.student);
                                             std::fflush(stdout);
                                           });
    std::printf("imitation done in %.0f s\n", std::chrono::duration<f64>(std::chrono::steady_clock::now() - t0).count());
    begin_practice(ppo, recipe);
    (void)r;
    // What imitation alone gives (and where practice can start again from: --resume).
    const std::string stem = o.out.size() > 5 && o.out.substr(o.out.size() - 5) == ".onnx" ? o.out.substr(0, o.out.size() - 5) : o.out;
    write_file(stem + "_nachgeahmt.onnx", export_onnx(ppo.actor(), ppo.actor_normalizer(), micro_duck_metadata(o.task, recipe.servo)));
    if (!o.checkpoint.empty()) write_file(o.checkpoint + ".nachgeahmt", ppo.save());
  }
  FILE* log = o.log.empty() ? nullptr : std::fopen(o.log.c_str(), o.resume.empty() ? "w" : "a");
  if (log && o.resume.empty())
    std::fprintf(log, "iteration,steps,seconds,mean_reward,mean_return,mean_length,episodes,value_loss,entropy,mean_std,learning_rate,steps_per_second,jumps,height_mm,flight_s,falls\n");
  std::printf("training %s: %d envs on %d threads, %d steps each per iteration, physics %d sub-steps, warm start %s\n", o.task.c_str(), o.envs,
              threads, recipe.ppo.steps_per_env, recipe.substeps, !o.resume.empty() ? "(resumed)" : carried ? "(another training's learner)" : !o.warm_from.empty() ? o.warm_from.c_str() : recipe.warm_start.empty() ? "none" : recipe.warm_start.c_str());
  const auto start = std::chrono::steady_clock::now();
  bool jumped = false;
  for (i32 it = ppo.iteration() + 1; it <= o.iterations && !stop_requested; ++it) {
    before_learning(ppo, recipe, fresh_critic);
    const IterationStats s = train_iteration(ppo, backend);
    const f64 seconds = std::chrono::duration<f64>(std::chrono::steady_clock::now() - start).count();
    const f64 sps = static_cast<f64>(o.envs) * recipe.ppo.steps_per_env / (s.collect_seconds + s.learn_seconds);
    JumpReport rep;
    const bool evaluated = o.task == "jump" && o.eval_every > 0 && it % o.eval_every == 0;
    if (evaluated) rep = evaluate_jump(act_ppo, &ppo, 5, 1000, game::kWalkerSubsteps);
    std::printf("it %5d  %8.0f s  return %7.3f  len %5.1f  value %7.4f  std %.3f  lr %.1e  %5.0f steps/s (collect %.2fs, learn %.2fs)", s.iteration, seconds,
                s.mean_return, s.mean_length, s.value_loss, s.mean_std, s.learning_rate, sps, s.collect_seconds, s.learn_seconds);
    if (evaluated) std::printf("  | jumps %d/5 up %.1f mm rise %.1f mm flight %.2f s tilt %.0f falls %d", rep.jumps, rep.height_mm, rep.rise_mm, rep.flight_s, rep.tilt_deg, rep.falls);
    if (distiller) std::printf("  | imitation loss %.5f (stand expert %.0f%%, walk anchor %.0f%% of frames)", s.bc_loss, 100.0 * s.bc_expert_share, 100.0 * s.bc_anchor_share);
    std::printf("\n");
    if (evaluated && rep.jumps >= 4 && !jumped) {
      jumped = true;
      std::printf("FIRST REAL JUMP at iteration %d: %lld steps, %.0f s (%d threads)\n", s.iteration, static_cast<long long>(s.steps), seconds, threads);
      write_file(o.out, export_onnx(ppo.actor(), ppo.actor_normalizer(), micro_duck_metadata(o.task, recipe.servo)));
    }
    std::fflush(stdout);
    if (log) {
      std::fprintf(log, "%d,%lld,%.1f,%g,%g,%g,%d,%g,%g,%g,%g,%.0f,%d,%.1f,%.3f,%d\n", s.iteration, static_cast<long long>(s.steps), seconds, s.mean_reward,
                   s.mean_return, s.mean_length, s.episodes, s.value_loss, s.entropy, s.mean_std, s.learning_rate, sps, evaluated ? rep.jumps : -1,
                   rep.height_mm, rep.flight_s, rep.falls);
      std::fflush(log);
    }
    const bool keep = o.keep_every > 0 && it % o.keep_every == 0;
    auto kept_as = [&](i32 round, const char* kind) {
      char name[64];
      std::snprintf(name, sizeof name, "_it%05d.%s", round, kind);
      return (o.out.size() > 5 && o.out.substr(o.out.size() - 5) == ".onnx" ? o.out.substr(0, o.out.size() - 5) : o.out) + name;
    };
    if (keep && !o.full_checkpoint)  // snapshots to choose from afterwards
      write_file(kept_as(it, "onnx"), export_onnx(ppo.actor(), ppo.actor_normalizer(), micro_duck_metadata(o.task, recipe.servo)));
    const bool snapshot = it % o.save_every == 0 || it == o.iterations || stop_requested;
    if (o.progress_json || o.full_checkpoint) {
      json::Value v = json::Value::object();
      v.set("iteration", s.iteration); v.set("steps", static_cast<f64>(s.steps));
      v.set("episodes", s.episodes); v.set("meanReturn", static_cast<f64>(s.mean_return));
      v.set("meanLength", static_cast<f64>(s.mean_length)); v.set("meanStd", static_cast<f64>(s.mean_std));
      v.set("collectSeconds", static_cast<f64>(s.collect_seconds)); v.set("learnSeconds", static_cast<f64>(s.learn_seconds));
      v.set("sps", sps); v.set("snapshot", snapshot);
      if (snapshot && !stop_requested) {
        json::Value report;
        const std::string result = evaluate_training(recipe, ppo, 5);
        if (!result.empty() && json::parse(result, report)) v.set("report", report);
      }
      checkpoint_progress=json::stringify(v);
    }
    if (snapshot) {
      if ((!jumped || !o.stop_after_jump) && !write_file(o.out, export_onnx(ppo.actor(), ppo.actor_normalizer(), micro_duck_metadata(o.task, recipe.servo)))) {
        std::fprintf(stderr, "cannot write network\n"); if (log) std::fclose(log); return 1;
      }
      if (!save_checkpoint()) {
        std::fprintf(stderr, "cannot write checkpoint\n"); if (log) std::fclose(log); return 1;
      }
    }
    if(o.full_checkpoint && !snapshot && !save_checkpoint()){
      std::fprintf(stderr,"cannot commit complete training checkpoint\n");
      if(log)std::fclose(log);
      return 1;
    }
    // This round's checkpoint stays, a file nobody writes again: round, network and learner of one moment, for mag's
    // check (mag_netz.py). The last four of them, that a check has hours to come round.
    if (keep && o.full_checkpoint && !o.checkpoint.empty()) {
      const std::string now = kept_as(it, "ckpt");
      std::remove(now.c_str());
      if (::link(o.checkpoint.c_str(), now.c_str()) != 0 && !write_file(now, read_file(o.checkpoint)))
        std::fprintf(stderr, "cannot keep the checkpoint of round %d\n", it);
      if (it > 4 * o.keep_every) std::remove(kept_as(it - 4 * o.keep_every, "ckpt").c_str());
    }
    if(o.progress_json){
      std::printf("KERN_PROGRESS %s\n",checkpoint_progress.c_str());std::fflush(stdout);
    }
    if (jumped && o.stop_after_jump) break;
  }
  if (log) std::fclose(log);
  if (stop_requested) {
    if (!write_file(o.out, export_onnx(ppo.actor(), ppo.actor_normalizer(), micro_duck_metadata(o.task, recipe.servo)))) return 1;
    if (!save_checkpoint()) return 1;
    std::printf("stopped at iteration %d\n", ppo.iteration());
  }
  std::printf("wrote %s\n", o.out.c_str());
  return 0;
}

}  // namespace kern::lehrer
