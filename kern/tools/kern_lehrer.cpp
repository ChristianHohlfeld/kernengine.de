// kern_lehrer: trains a Micro Duck policy headless on all cores (docs/lehrer.md).
//
//   kern/tools/lehrer.sh                      builds kern/build/kern_lehrer (native, optimised)
//   kern_lehrer --task jump --iterations 600 --out jump.onnx
//   kern_lehrer --eval jump.onnx               the jump on the clean robot in the Studio's physics
//
// Long runs (on a server, say): --checkpoint run.ckpt saves the whole learner every --save-every
// iterations; --resume run.ckpt carries on from it.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <array>
#include <iterator>
#include <map>
#include <string>
#include <thread>
#include <vector>
#if defined(__unix__) || defined(__APPLE__)
#include <unistd.h>
#include <fcntl.h>
#endif

#include "kern/game/servo.h"
#include "kern/game/walker.h"
#include "kern/game/walker_policy.h"
#include "kern/lehrer/backend.h"
#include "kern/lehrer/checkpoint.h"
#include "kern/lehrer/hip_dense.h"
#include "kern/lehrer/env.h"
#include <dirent.h>

#include "kern/lehrer/kalibrierung.h"
#include "kern/lehrer/nullpunkte.h"
#include "kern/lehrer/onnx_export.h"
#include "kern/lehrer/ppo.h"
#include "kern/lehrer/recipe.h"
#include "kern/lehrer/vorbild.h"
#include "kern/lehrer/spielen.h"
#include "kern/core/json.h"
#include "kern/game/demos.h"
#include "kern/gfx/renderer.h"
#include "lehrer_train.h"

namespace kern::lehrer {
int print_kennung(i32 threads);  // lehrer_kennung.cpp
}

using namespace kern;
using namespace kern::lehrer;

namespace {
static_assert(std::atomic<bool>::is_always_lock_free);
std::atomic<bool> stop_requested{false};  // (SIGTERM / SIGINT with --progress-json: the training saves and ends)
void request_stop(int) { stop_requested.store(true, std::memory_order_relaxed); }

// The training's options (lehrer_train.h), and the tools' beside them.
struct Options : TrainOptions {
  std::string scenario, eval, trace;
  std::string command;  // --kommando vx,vy,wz: --trace holds this command (velocity)
  // --trace of the standup task for a comparison (tools/referenz/aufstehen_soll.py):
  std::string start;         // --start front|back|sitting|standing|side: the episode's start, held, on the clean robot
  bool own_commands = false; // --befehle: with --start, the recipe's own head and body commands instead of the plain stand
  i32 round = -1;            // --runde N: the task's curricula as at PPO iteration N
  std::string state;         // --zustand out.json: every tick's state as the task reads it, and its terms in full
  // --als-lehrer (with --eval --task velstand): a stand-up network as velstand's stand teacher sees
  // the duck - twist zeroed, and past the mask's tilt the joints too (distill.h expert_input) -
  // driving it closed loop: does the teacher get up from what it is shown?
  bool as_teacher = false;
  bool joints = false;  // --gelenke: --trace prints the 14 joints of every tick too
  bool collisions = false;  // --kollisionen: what the task's duck collides (tools/referenz/kollisionen.py)
  std::string referenz, pruefstand;
  std::string drives;   // --messfahrt-pruefen: BAM logs of kern_robotd --messfahrt (a folder, or files), judged against the servo's model
  std::string fit, fit_name, fit_source;  // --servo-aus-fit bam.json --name N [--quelle text]: a servo profile of one's own fit
  bool zero_table = false;                // --nullpunkte-tabelle: the ends the self-calibration expects
  bool end_study = false;                 // --enden-studie: the bounded probe held against ducks that end where their parts do
  float parts_off_deg = 0;                // --teile: how far those parts may be from Pollen's
  bool zero_study = false;                // --nullpunkte-studie: the self-calibration held against a duck whose errors are known
  f32 zero_error_deg = 10;                // --fehler GRAD: how far its joints' zeros and its IMU's mounting are off, at most
  std::string real_profile;               // --echt-profil NAME: the servos of that duck (another fit than the model's: a real duck is not its model)
  std::string calibrate, holdout, compare, examples, demo_search, demo_check, play_eval;
  i32 play = 0;
  std::string policies;
  std::string walking;  // --laufnetz: this network walks in place of velstand (the other direction: a network trained in Kern)
  std::string replay;   // --aktionen soll.json: the reference's actions tick by tick in place of the network (open loop)
  i32 randomized = 0;
  std::string play_net, play_practice;
  i32 episodes = 10;
  i32 fingerprint = 0;
  bool kennung = false;
};

void act_onnx(void* user, const f32* o, f32* a) { static_cast<const game::WalkerPolicy*>(user)->run(o, a); }


/// One clean episode of `policy`, tick by tick: the trunk's height, contacts and every reward term.
std::vector<std::string> split(const std::string& list);
void json_numbers(FILE* f, const f32* v, int n);
void json_vec(FILE* f, Vec3 v);

// --kontakte mujoco|warp: which simulator's contact points the soles take (docs/referenzvergleich.md).
// --referenz takes Pollen's CPU MuJoCo's (the SOLL: scripts/infer_policy.py) unless "warp"; --trace
// takes MuJoCo Warp's (what Pollen trains in, and Kern's training) unless "mujoco".
std::string kontakte;
bool referenz_warp_contacts() { return kontakte == "warp"; }

int trace(const Options& o) {
  game::WalkerPolicy p;
  std::string err;
  std::unique_ptr<JumpTeacher> teacher;  // --trace builtin / demo.json: the demonstration itself
  if (o.trace == "builtin" || (o.trace.size() > 5 && o.trace.substr(o.trace.size() - 5) == ".json")) {
    JumpDemo d;
    if (!load_demo(o.trace, d)) return 1;
    teacher = std::make_unique<JumpTeacher>(d);
  } else {
    const std::vector<u8> bytes = read_file(o.trace);
    if (bytes.empty() || !game::parse_onnx_policy(Span<const u8>(bytes.data(), bytes.size()), p, &err)) {
      std::fprintf(stderr, "cannot read %s: %s\n", o.trace.c_str(), err.c_str());
      return 1;
    }
  }
  std::unique_ptr<Task> task;
  if (!o.start.empty()) {
    // A stand-up from one of the recipe's starts, held (evaluate_standup's): the plain stand, or with
    // --befehle the recipe's own commands as it draws them.
    i32 start = -1;
    for (i32 k = 0; k < kStandupStarts; ++k) if (o.start == standup_start_name(k)) start = k;
    if (o.task != "standup" || start < 0) {
      std::fprintf(stderr, "--start front|back|sitting|standing|side: a start of the standup task (--task standup)\n");
      return 1;
    }
    task = make_standup_task(start, !o.own_commands);
  } else if (o.own_commands) {
    std::fprintf(stderr, "--befehle: with --start (without it the task draws its own commands anyway)\n");
    return 1;
  } else {
    task = make_task(o.task);
  }
  DuckEnv env(std::move(task), 1000 + o.seed, game::kWalkerSubsteps);
  if (kontakte == "mujoco") env.use_cpu_mujoco_contacts();
  if (!o.profile.empty() || o.robot_mass > 0) {  // (--profil, --masse: a network trained for another robot, on that one)
    if (!load_profile(o.profile, env.servo, o.robot_mass)) return 1;
  }
  env.task().randomize = o.randomized != 0;
  if (o.randomized) env.task().progress(100000);
  if (o.round >= 0) env.task().progress(o.round);
  if (!o.command.empty()) {
    const std::vector<std::string> c = split(o.command);
    const f32 twist[3] = {c.size() > 0 ? std::strtof(c[0].c_str(), nullptr) : 0.0f, c.size() > 1 ? std::strtof(c[1].c_str(), nullptr) : 0.0f,
                          c.size() > 2 ? std::strtof(c[2].c_str(), nullptr) : 0.0f};
    if (c.size() != 3 || !env.task().hold_command(twist)) {
      std::fprintf(stderr, "--kommando vx,vy,wz: three numbers, for a task that takes a command (velocity)\n");
      return 1;
    }
  }
  env.reset();
  const f32 z0 = env.probe().position.z;
  // --zustand: what the task's terms read, tick by tick, in real units - the trunk's place, attitude
  // (w, x, y, z), its origin's velocity and its turning in the world, the joints relative to home, the
  // action, the observation the policy acted on (its slots 48..60 are the commands), each servo's motor
  // torque, the robot's angular momentum, the pairs of its own links in contact, the joints' speeds, the
  // floor's push on the housings, the head and the trunk (walker_ground_forces), whether the episode
  // ended there - and every term in full.
  FILE* state = nullptr;
  auto write_pose = [&](const game::GameWorld::WalkerProbe& q) {
    const f32 r[4] = {q.rotation.w, q.rotation.x, q.rotation.y, q.rotation.z};
    std::fprintf(state, "\"p\":");
    json_vec(state, q.position);
    std::fprintf(state, ",\"q\":");
    json_numbers(state, r, 4);
    std::fprintf(state, ",\"gelenk\":");
    json_numbers(state, q.joint, kActions);
  };
  if (!o.state.empty()) {
    state = std::fopen(o.state.c_str(), "w");
    if (!state) { std::fprintf(stderr, "cannot write %s\n", o.state.c_str()); return 1; }
    std::fprintf(state, "{\"task\":\"%s\",\"start\":{\"name\":\"%s\",", env.task().name().c_str(), o.start.c_str());
    write_pose(env.probe());
    std::fprintf(state, "},\"ticks\":[");
  }
  for (;;) {
    f32 a[kActions], seen[kObs];
    std::memcpy(seen, env.observation(), sizeof seen);
    if (teacher) teacher->act(env.observation(), env.probe(), env.steps(), a);
    else p.run(env.observation(), a);
    const Env::Step s = env.step(a);
    const auto& q = env.probe();
    if (state) {
      game::GameWorld::WalkerMotion m;
      env.world().walker_motion(env.duck(), m);
      std::fprintf(state, "%s\n{", env.steps() > 1 ? "," : "");
      write_pose(q);
      std::fprintf(state, ",\"v\":");
      json_vec(state, q.rotation.rotate(m.root_velocity));
      std::fprintf(state, ",\"w\":");
      json_vec(state, q.spin);
      std::fprintf(state, ",\"aktion\":");
      json_numbers(state, a, kActions);
      std::fprintf(state, ",\"obs\":");
      json_numbers(state, seen, kObs);
      std::fprintf(state, ",\"moment\":");
      json_numbers(state, q.servo_motor, kActions);
      std::fprintf(state, ",\"drehimpuls\":");
      json_vec(state, m.angular_momentum);
      std::fprintf(state, ",\"tempo\":");
      json_numbers(state, q.joint_speed, kActions);
      game::GameWorld::WalkerGroundForces f;
      if (!env.world().walker_ground_forces(env.duck(), f)) f = {};
      std::fprintf(state, ",\"boden\":{\"gehaeuse\":");
      json_vec(state, f.housings);
      std::fprintf(state, ",\"kopf\":");
      json_vec(state, f.head);
      std::fprintf(state, ",\"rumpf\":");
      json_vec(state, f.trunk);
      std::fprintf(state, "},\"ende\":%d", s.terminal ? 1 : 0);
      std::fprintf(state, ",\"selbst\":%d,\"anteile\":{", m.self_contacts);
      bool first = true;
      for (const auto& [name, v] : env.task().terms) {
        std::fprintf(state, "%s\"%s\":%.9g", first ? "" : ",", name, static_cast<double>(v));
        first = false;
      }
      std::fprintf(state, "}}");
    }
    std::printf("%4d  z %+6.1f mm  feet %d%d body %d  up %.2f  tilt x %+.2f y %+.2f |", env.steps(), (q.position.z - z0) * 1000, q.foot_contact[0], q.foot_contact[1],
                q.body_contact, -q.gravity.z, q.gravity.x, q.gravity.y);
    for (const auto& [name, v] : env.task().terms)
      if (v != 0) std::printf(" %s %.4g", name, v);
    std::printf("\n");
    if (o.joints) {
      // (a line of its own, without the bar the terms' line has: the 14 joints relative to home, rad)
      std::printf("gelenke");
      for (i32 j = 0; j < kActions; ++j) std::printf(" %.6f", static_cast<double>(q.joint[j]));
      std::printf("\n");
    }
    if (s.terminal || s.timeout) break;
  }
  std::printf("return %.3f\n", env.episode_return());
  if (state) {
    std::fprintf(state, "\n]}\n");
    std::fclose(state);
  }
  return 0;
}

/// --kollisionen [--task T]: what the task's duck can collide, as JSON on stdout - every collider of its
/// links (the MJCF body, the geom's name or mesh, Box3D's category and mask, friction, priority), the
/// pairs of links that never collide, and the floor's channel. tools/referenz/kollisionen.py holds it
/// against the model Pollen's training builds.
int print_collisions(const Options& o) {
  const std::unique_ptr<Task> task = make_task(o.task);
  const game::DuckCollisionSet set = game::micro_duck_collision_set(task->gear_play(), task->collisions());
  const game::ColliderComponent floor;  // (the level's ground: a collider as it comes)
  const game::DuckCollisions model = task->collisions();
  std::printf("{\"aufgabe\": \"%s\", \"modell\": \"%s\", \"boden\": {\"category\": %u, \"mask\": %u, \"condim\": %d},\n \"koerper\": [", o.task.c_str(),
              model == game::DuckCollisions::walking ? "walking" : model == game::DuckCollisions::all ? "all" : model == game::DuckCollisions::standup ? "standup" : "scene", floor.category, floor.mask, floor.condim == 1 ? 1 : 3);
  for (std::size_t i = 0; i < set.colliders.size(); ++i) {
    const game::DuckCollider& c = set.colliders[i];
    std::printf("%s\n  {\"glied\": \"%s\", \"teil\": \"%s\", \"category\": %u, \"mask\": %u, \"reibung\": %.9g, \"prioritaet\": %d, \"condim\": %d}", i ? "," : "",
                c.body.c_str(), c.part.c_str(), c.category, c.mask, static_cast<double>(c.friction), c.priority, c.condim);
  }
  std::printf("],\n \"nie\": [");
  for (std::size_t i = 0; i < set.never.size(); ++i) std::printf("%s[\"%s\", \"%s\"]", i ? ", " : "", set.never[i][0].c_str(), set.never[i][1].c_str());
  std::printf("]}\n");
  return 0;
}

/// Does a walking network walk (stand, forward, turn on the clean robot; then as training varies it)?
/// Prints what it measured; returns the verdict and, for a pass, what it did, else why not.
std::pair<bool, std::string> judge_walk(const Options& o, const game::WalkerPolicy& net, const Recipe& recipe) {
    game::WalkerPolicy p = net;
    const f32 seconds = 20;
    const WalkReport r = evaluate_walking(act_onnx, &p, recipe, seconds);
    std::printf("%s (clean robot, each command held %.0f s, measured after 2 s)\n", o.eval.c_str(), static_cast<double>(seconds));
    const WalkTrial* trials[3] = {&r.stand, &r.forward, &r.turn};
    const char* names[3] = {"stand", "forward", "turn"};
    for (i32 k = 0; k < 3; ++k) {
      const WalkTrial& t = *trials[k];
      std::printf("  %-8s command %+.2f m/s %+.2f rad/s:  speed %+.3f m/s  yaw rate %+.3f rad/s  touchdowns %.2f /s  %s after %.1f s  self-contact ticks %d\n", names[k],
                  static_cast<double>(t.command[0]), static_cast<double>(t.command[2]), static_cast<double>(t.speed), static_cast<double>(t.rate),
                  static_cast<double>(t.touchdowns), t.fell ? "FELL" : "upright", static_cast<double>(t.seconds), t.self_contact_ticks);
    }
    const i32 n = std::max(o.episodes, 32);
    const WalkSweep w = evaluate_walking_randomised(act_onnx, &p, recipe, n, 5000, seconds);
    std::printf("%s (randomised as in training at its end: build, servos, sensors, start, pushes; its own commands; %d episodes of up to %.0f s; servos %s)\n",
                o.eval.c_str(), w.episodes, static_cast<double>(seconds), recipe.servo.name.c_str());
    std::printf("  falls %d of %d, stood %.1f of %.0f s, self-contact ticks %d (upright %d, in a fall's last second %d, else tilted)\n", w.falls, w.episodes,
                static_cast<double>(w.seconds), static_cast<double>(seconds) * w.episodes, w.self_contact_ticks, w.self_contact_upright, w.self_contact_falling);
    std::printf("  tracking: speed error %.3f m/s (commanded %.3f), yaw rate error %.3f rad/s (commanded %.3f)\n", static_cast<double>(w.speed_error),
                static_cast<double>(w.speed_commanded), static_cast<double>(w.rate_error), static_cast<double>(w.rate_commanded));
    // The verdict (docs/eigene-ente.md, "Trainieren"): is this a network to put on the duck? On the
    // clean robot it stands still, walks at half the commanded speed or more (a network of a young
    // training shuffles: 0.07 m/s at 0.3), turns at half the commanded rate or more, and does not
    // fall in any of the three; as training varies the robot it falls in no more than one episode of
    // sixteen. The last line of the output, for a script to read (mag-bericht.sh); the exit code stays 0.
    std::string why;
    char part[160];
    auto fails = [&](const char* format, double a, double b) {
      std::snprintf(part, sizeof part, format, a, b);
      why += (why.empty() ? "" : "; ") + std::string(part);
    };
    if (r.stand.fell || r.forward.fell || r.turn.fell) fails("fell on the clean robot (%.0f of 3 trials)%.0s", r.falls(), 0);
    if (std::fabs(r.stand.speed) > 0.05f) fails("standing it drifts at %.3f m/s (over %.2f)", std::fabs(r.stand.speed), 0.05);
    if (r.forward.speed < 0.5f * r.forward.command[0]) fails("forward %.3f m/s, under %.2f", r.forward.speed, 0.5 * r.forward.command[0]);
    if (r.turn.rate < 0.5f * r.turn.command[2]) fails("turning %.3f rad/s, under %.2f", r.turn.rate, 0.5 * r.turn.command[2]);
    if (w.falls * 16 > w.episodes) fails("falls %.0f of %.0f varied episodes", w.falls, w.episodes);
    if (!why.empty()) return {false, why};
    std::snprintf(part, sizeof part, "stands, walks %.3f m/s at %.1f, turns %.3f rad/s at %.1f, falls %d of %d varied episodes", static_cast<double>(r.forward.speed),
                  static_cast<double>(r.forward.command[0]), static_cast<double>(r.turn.rate), static_cast<double>(r.turn.command[2]), w.falls, w.episodes);
    return {true, part};
}

/// Does a stand-up network get up (from each start on the clean robot; then as training varies it)?
/// Prints what it measured; returns the verdict and, for a pass, what it did, else why not.
/// A network driven as velstand's stand teacher sees the duck (--als-lehrer): its input is the
/// distillation's (expert_input), masked on the frames the distillation masks.
struct AsTeacher {
  const game::WalkerPolicy* net;
  const ExpertBcConfig* bc;
};
void act_as_teacher(void* user, const f32* o, f32* a) {
  const AsTeacher& t = *static_cast<const AsTeacher*>(user);
  f32 in[kObs];
  expert_input(*t.bc, o, expert_masked(*t.bc, o), in);
  t.net->run(in, a);
}

std::pair<bool, std::string> judge_standup(const Options& o, const game::WalkerPolicy& net, const Recipe& recipe) {
    game::WalkerPolicy p = net;
    AsTeacher teacher{&p, &recipe.bc};
    const ActFn act = o.as_teacher ? act_as_teacher : act_onnx;
    void* user = o.as_teacher ? static_cast<void*>(&teacher) : static_cast<void*>(&p);
    if (o.as_teacher)
      std::printf("as velstand's stand teacher sees the duck: the twist zeroed, tilted past %.0f degrees the joint columns too\n", static_cast<double>(recipe.bc.expert_mask_tilt_deg));
    const StandupReport r = evaluate_standup(act, user, recipe);
    std::printf("%s (clean robot, one 6 s episode from each start, every command at zero; up: trunk at %.2f m or higher, tilted %.0f degrees or less, to the end)\n", o.eval.c_str(),
                static_cast<double>(kUpHeight), static_cast<double>(kUpTilt));
    for (i32 k = 0; k < kStandupStarts; ++k) {
      const StandupTrial& t = r.trial[k];
      if (t.up) std::printf("  %-8s up after %.1f s  (trunk %.3f m, tilt %.0f deg at the end; fastest turn %.1f rad/s)\n", standup_start_name(k), static_cast<double>(t.seconds),
                            static_cast<double>(t.height), static_cast<double>(t.tilt), static_cast<double>(t.peak_spin));
      else std::printf("  %-8s NOT UP  (trunk %.3f m, tilt %.0f deg at the end; fastest turn %.1f rad/s)\n", standup_start_name(k), static_cast<double>(t.height),
                       static_cast<double>(t.tilt), static_cast<double>(t.peak_spin));
    }
    const i32 n = std::max(o.episodes, 64);
    const StandupSweep w = evaluate_standup_randomised(act, user, recipe, n, 5000);
    std::printf("%s (randomised as in training at its end: build, servos, sensors, pushes; its own starts, every command at zero; %d episodes of 6 s; servos %s)\n", o.eval.c_str(), w.episodes,
                recipe.servo.name.c_str());
    std::printf("  up %d of %d:", w.up, w.episodes);
    for (i32 k = 0; k < 4; ++k) std::printf(" %s %d of %d%s", standup_start_name(k), w.got_up[k], w.started[k], k < 3 ? "," : "\n");
    // The verdict (docs/lehrer.md, "standup"): a network to put on the duck gets up from every start
    // on the clean robot and, as training varies the robot, in nine episodes of ten. The last line of
    // the output, for a script to read; the exit code stays 0.
    std::string why;
    for (i32 k = 0; k < kStandupStarts; ++k)
      if (!r.trial[k].up) why += (why.empty() ? "not up from " : ", ") + std::string(standup_start_name(k));
    if (w.up * 10 < w.episodes * 9) {
      char part[96];
      std::snprintf(part, sizeof part, "%sup in %d of %d varied episodes (under nine in ten)", why.empty() ? "" : "; ", w.up, w.episodes);
      why += part;
    }
    if (!why.empty()) return {false, why};
    char done[128];
    std::snprintf(done, sizeof done, "up from front, back, sitting, standing and side; up in %d of %d varied episodes", w.up, w.episodes);
    return {true, done};
}

int evaluate(const Options& o) {
  game::WalkerPolicy p;
  std::string err;
  const std::vector<u8> bytes = read_file(o.eval);
  if (bytes.empty() || !game::parse_onnx_policy(Span<const u8>(bytes.data(), bytes.size()), p, &err)) {
    std::fprintf(stderr, "cannot read %s: %s\n", o.eval.c_str(), err.c_str());
    return 1;
  }
  // The verdict: the last line of the output, for a script to read (mag-bericht.sh); the exit code stays 0.
  if (o.task == "velocity" || o.task == "standup" || o.task == "velstand") {
    Recipe recipe = recipe_for(o.task);
    if (!load_profile(o.profile, recipe.servo, o.robot_mass)) return 1;  // (--profil, --masse: a network trained for another robot, on that one)
    std::pair<bool, std::string> v;
    if (o.as_teacher && o.task != "velstand") {
      std::fprintf(stderr, "--als-lehrer: with --task velstand (its stand teacher)\n");
      return 1;
    }
    if (o.task == "velocity") v = judge_walk(o, p, recipe);
    else if (o.task == "standup" || o.as_teacher) v = judge_standup(o, p, recipe);
    else {
      // The one network (docs/lehrer.md, "velstand"): it walks as a walking network must, on the robot
      // it trained on, and gets up as a stand-up network must, on the same robot.
      const auto w = judge_walk(o, p, recipe), u = judge_standup(o, p, recipe);
      v.first = w.first && u.first;
      v.second = v.first ? w.second + "; " + u.second : (w.first ? "" : "walking: " + w.second) + (!w.first && !u.first ? "; " : "") + (u.first ? "" : "getting up: " + u.second);
    }
    std::printf("verdict: %s (%s)\n", v.first ? "PASS" : "FAIL", v.second.c_str());
    return 0;
  }
  print_report((o.eval + " (clean robot)").c_str(), evaluate_jump(act_onnx, &p, o.episodes, 1000, game::kWalkerSubsteps));
  print_report((o.eval + " (randomised: build, servos, sensors, start)").c_str(), evaluate_jump(act_onnx, &p, o.episodes, 5000, game::kWalkerSubsteps, true));
  return 0;
}

std::vector<i32> parse_dims(const char* s) {
  std::vector<i32> out;
  while (*s) {
    out.push_back(std::atoi(s));
    while (*s && *s != ',') ++s;
    if (*s == ',') ++s;
  }
  return out;
}

std::vector<std::string> split(const std::string& list) {
  std::vector<std::string> out;
  std::size_t at = 0;
  while (at <= list.size()) {
    const std::size_t end = list.find(',', at);
    const std::string item = list.substr(at, end == std::string::npos ? std::string::npos : end - at);
    if (!item.empty()) out.push_back(item);
    if (end == std::string::npos) break;
    at = end + 1;
  }
  return out;
}

bool load_bench(const std::string& list, std::vector<ServoLog>& out) {
  for (const std::string& f : split(list)) {
    const std::vector<u8> bytes = read_file(f);
    ServoLog l;
    std::string err;
    if (bytes.empty() || !parse_servo_log(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()), l, &err)) {
      std::fprintf(stderr, "cannot read the bench log %s: %s\n", f.c_str(), err.c_str());
      return false;
    }
    l.name = f;
    out.push_back(std::move(l));
  }
  return true;
}

// --messfahrt-pruefen: is the servo that was driven the one the model describes (kalibrierung.h,
// docs/roboter.md "Messfahrt")? 0: it fits or is borderline, 3: it differs, 1: the logs cannot be read.
int judge_drives(const Options& o) {
  game::ServoProfile servo;
  if (!load_profile(o.profile.empty() ? "hd1910" : o.profile, servo)) return 1;
  std::vector<std::string> files;
  for (const std::string& item : split(o.drives)) {
    if (DIR* dir = opendir(item.c_str())) {   // a folder: its *.json, by name (record.py names a log by its time)
      std::vector<std::string> inside;
      while (const dirent* e = readdir(dir)) {
        const std::string name = e->d_name;
        if (name.size() > 5 && name.compare(name.size() - 5, 5, ".json") == 0) inside.push_back(item + "/" + name);
      }
      closedir(dir);
      std::sort(inside.begin(), inside.end());
      files.insert(files.end(), inside.begin(), inside.end());
    } else {
      files.push_back(item);
    }
  }
  std::vector<BamDrive> drives;
  for (const std::string& f : files) {
    const std::vector<u8> bytes = read_file(f);
    BamDrive d;
    std::string err;
    if (bytes.empty() || !parse_bam_drive(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()), d, &err)) {
      std::fprintf(stderr, "cannot read the drive %s: %s\n", f.c_str(), bytes.empty() ? "no such file, or empty" : err.c_str());
      return 1;
    }
    const std::size_t slash = f.find_last_of('/');
    d.name = slash == std::string::npos ? f : f.substr(slash + 1);
    drives.push_back(std::move(d));
  }
  BamJudgement j;
  std::string err;
  if (!judge_bam_drives(servo, drives, j, &err)) {
    std::fprintf(stderr, "--messfahrt-pruefen %s: %s\n", o.drives.c_str(), err.c_str());
    return 1;
  }
  std::fputs(bam_judgement_text(j, servo).c_str(), stdout);
  return j.verdict == BamVerdict::differs ? 3 : 0;
}

void print_profile(const game::ServoProfile& p) {
  std::printf("  K %.4f N*m/rad  D %.5f N*m*s/rad  F %.5f N*m  T %.4f N*m  armature %.6f kg*m^2  delay %.1f ms\n", p.stiffness, p.damping, p.friction,
              p.torque, p.armature, p.delay * 1000);
}

const char* const kDuckJointNames[14] = {"left_hip_yaw", "left_hip_roll", "left_hip_pitch", "left_knee", "left_ankle", "neck_pitch", "head_pitch", "head_yaw", "head_roll",
                                         "right_hip_yaw", "right_hip_roll", "right_hip_pitch", "right_knee", "right_ankle"};

// kern_lehrer --nullpunkte-tabelle: the ends the self-calibration expects, measured on the model
// (kern/src/robot/self_calib_table.inc is this output).
int zero_table(const Options& o) {
  game::ServoProfile model;
  if (!load_profile(o.profile.empty() ? "hd1910" : o.profile, model)) return 1;
  const robot::StopTable t = lehrer::make_stop_table(model);
  auto row = [](const char* name, const f32* v, int n) { std::printf("    {"); for (int i = 0; i < n; ++i) std::printf("%s%.5ff", i ? ", " : "", static_cast<double>(v[i])); std::printf("},  // %s\n", name); };
  std::printf("// Written by kern_lehrer --nullpunkte-tabelle (servos %s): the ends of the joints' travel, rad.\nconst StopTable kStopTable = {\n", model.name.c_str());
  row("low", t.low, robot::kProbeJoints); row("high", t.high, robot::kProbeJoints); row("rest", t.rest, robot::kProbeJoints); row("gravity on its back", t.gravity_back, 3); row("gravity standing", t.gravity_standing, 3);
  std::printf("};\n");
  return 0;
}

// kern_lehrer --enden-studie: the bounded probe (robot/end_probe.h) held against simulated ducks whose joints end
// where the parts do. What the calibration file says of a joint is off by up to --fehler degrees, and is trusted to
// 12; the parts by up to --teile degrees. Exit 0: every joint that can be found is, within 2 degrees; 4: refused; 3: wrong.
int end_study(const Options& o) {
  game::ServoProfile real;
  if (!load_profile(o.real_profile.empty() ? "hd1910" : o.real_profile, real)) return 1;
  const u64 seed = o.seed ? o.seed : 1;
  lehrer::Rng rng(seed);
  constexpr float kDeg = 0.0174532925f;
  lehrer::ZeroError truth;
  for (f32& e : truth.joint) e = rng.uniform(-o.zero_error_deg, o.zero_error_deg) * kDeg;
  f32 known[14] = {}, within[14], took = 0, past = 0;
  for (f32& w : within) w = 12 * kDeg;
  const robot::EndProbe p = lehrer::simulate_ends(truth, real, known, within, o.parts_off_deg * kDeg, seed + 1, &took, &past);
  static const char* const said[] = {"kept", "open", "good", "GAVE WAY", "DISAGREE", "MISSED"};
  std::printf("ends study: file off up to %.0f deg, parts up to %.1f, seed %llu, servos %s, %.0f s, furthest past the model's limits %.1f deg\n", static_cast<double>(o.zero_error_deg),
              static_cast<double>(o.parts_off_deg), static_cast<unsigned long long>(seed), real.name.c_str(), static_cast<double>(took), static_cast<double>(past) / 0.0174532925);
  double worst = 0;
  lehrer::ZeroError after = truth;
  for (int j = 0; j < 14; ++j) {
    const bool good = p.result(j) == robot::EndProbe::Result::good;
    const double left = (p.error(j) - truth.joint[j]) * 57.2957795;
    std::printf("  %-16s wrong %+6.2f  found %+6.2f  left %+6.2f  %s\n", kDuckJointNames[j], truth.joint[j] * 57.2957795, p.error(j) * 57.2957795, left, said[static_cast<int>(p.result(j))]);
    if (good) { worst = std::max(worst, std::fabs(left)); after.joint[j] -= p.error(j); }
  }
  // (stood, corrected, stood again: a hip that is off lifts its sole's edge, and one reading sees only a part of it)
  f32 hips[2] = {};
  for (int round = 0; round < 3; ++round) {
    f32 more[2];
    lehrer::simulate_standing_hips(after, real, seed + 2 + static_cast<u64>(round), more);
    for (int k = 0; k < 2; ++k) { hips[k] += more[k]; after.joint[k ? 11 : 2] -= more[k]; }
  }
  for (int k = 0; k < 2; ++k) {
    const double left = (hips[k] - truth.joint[k ? 11 : 2]) * 57.2957795;
    std::printf("  %-16s wrong %+6.2f  found %+6.2f  left %+6.2f  standing\n", kDuckJointNames[k ? 11 : 2], truth.joint[k ? 11 : 2] * 57.2957795, hips[k] * 57.2957795, left);
    worst = std::max(worst, std::fabs(left));
  }
  std::printf("ends study: %s, the worst %.2f deg off\n", p.all_good() ? "all found" : "not all found", worst);
  return !p.all_good() ? 4 : worst <= 2.0 ? 0 : 3;
}

// kern_lehrer --nullpunkte-studie: the self-calibration held against a simulated duck whose errors are known. Its
// joint zeros and its IMU's mounting are off by up to --fehler degrees (drawn from --seed), it was laid down
// anyhow, its sensors have noise. --echt-profil gives it other servos than the model's: a real duck is not its
// model. Exit 0: calibrated, everything within 2 degrees; 4: refused, by itself; 3: called good and wrong.
int zero_study(const Options& o) {
  game::ServoProfile model, real;
  if (!load_profile(o.profile.empty() ? "hd1910" : o.profile, model)) return 1;
  real = model;
  if (!o.real_profile.empty() && !load_profile(o.real_profile, real)) return 1;
  const u64 seed = o.seed ? o.seed : 1;
  lehrer::Rng rng(seed);
  lehrer::ZeroError truth;
  const f32 most = o.zero_error_deg * 0.0174532925f;
  for (f32& e : truth.joint) e = rng.uniform(-most, most);
  f32 axis[3], length = 0;
  for (f32& a : axis) { a = rng.uniform(-1, 1); length += a * a; }
  length = std::sqrt(std::max(length, 1e-6f));
  const f32 half = 0.5f * rng.uniform(0, 3 * most), sn = std::sin(half) / length;
  truth.mount = Quat{axis[0] * sn, axis[1] * sn, axis[2] * sn, std::cos(half)};
  const robot::StopTable& table = robot::kStopTable;
  bool probed[14];
  for (bool& b : probed) b = true;
  f32 took = 0;
  const robot::StopProbe p = lehrer::simulate_stops(truth, real, table, probed, seed + 1, &took);
  std::printf("self-calibration study: errors up to %.1f deg, seed %llu, model servos %s, the duck's %s, %.0f s of moves\n%-16s %8s %8s %8s %8s   (deg)\n", static_cast<double>(o.zero_error_deg),
              static_cast<unsigned long long>(seed), model.name.c_str(), real.name.c_str(), static_cast<double>(took), "joint", "wrong", "found", "left", "disagree");
  static const char* const said[] = {"open", "good", "DISAGREE", "NO END", "kept"};
  double worst = 0;
  int good = 0;
  lehrer::ZeroError after = truth;
  for (int j = 0; j < 14; ++j) {
    const double left = (p.error(j) - truth.joint[j]) * 57.2957795;
    std::printf("%-16s %+8.2f %+8.2f %+8.2f %8.2f  %s\n", kDuckJointNames[j], truth.joint[j] * 57.2957795, p.error(j) * 57.2957795, left, p.mismatch(j) * 57.2957795, said[static_cast<int>(p.result(j))]);
    after.joint[j] -= p.error(j);
    if (p.result(j) == robot::StopProbe::Result::good) { worst = std::max(worst, std::fabs(left)); ++good; }
  }
  // (a duck with a joint not found is not calibrated: nothing is written, it is not stood on its feet)
  if (!p.all_good()) { std::printf("study: %d of 14 joints good, the worst of them %.2f deg off; not all found - refused\n", good, worst); return worst <= 2.0 ? 4 : 3; }
  f64 back[3], standing[3], mount[4], off = 0;
  const f64 none[4] = {1, 0, 0, 0};
  lehrer::simulate_gravity(false, after, real, seed + 2, back);
  lehrer::simulate_gravity(true, after, real, seed + 3, standing);
  if (!robot::mount_from_gravity(back, standing, table, none, mount, off)) { std::printf("the IMU's mounting: not two attitudes\n"); return 3; }
  // (found: sensor -> trunk; the truth is the sensor's turn against the trunk - the same turn)
  const f64 d = std::fabs(mount[0] * truth.mount.w + mount[1] * truth.mount.x + mount[2] * truth.mount.y + mount[3] * truth.mount.z);
  const double mount_left = 2 * std::acos(std::min(1.0, d)) * 57.2957795;
  std::printf("study: %d of 14 joints good, the worst of them %.2f deg off; imu mount was %.1f deg off, %.2f left (angle check %.2f)\n", good, worst, 2 * static_cast<double>(half) * 57.2957795, mount_left, off);
  return worst <= 2.0 && mount_left <= 2.0 ? 0 : 3;
}

// kern_lehrer --servo-aus-fit: BAM's fit of one's own servos becomes a servo profile file - the whole
// servo, its fit inside (docs/kalibrierung.md, "Der eigene Fit"). Training, the evaluation and the
// drive check take the file with --profil.
int servo_from_fit(const Options& o) {
  if (o.fit_name.empty()) {
    std::fprintf(stderr, "--servo-aus-fit needs --name (the servo's name: lower-case letters, digits, '-')\n");
    return 1;
  }
  const std::vector<u8> bytes = read_file(o.fit);
  game::ServoProfile p;
  std::string err;
  const std::string source = o.fit_source.empty() ? "BAM m6 fit of one's own HD-1910 (" + o.fit + "), at 7.4 V, P 5" : o.fit_source;
  if (bytes.empty() || !game::servo_profile_from_bam_fit(o.fit_name, source, std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()), p, &err)) {
    std::fprintf(stderr, "cannot read the fit %s: %s\n", o.fit.c_str(), bytes.empty() ? "no such file, or empty" : err.c_str());
    return 1;
  }
  const std::string out = o.out.empty() || o.out == "jump.onnx" ? o.fit_name + ".json" : o.out;
  const std::string text = game::to_json(p);
  if (!write_file(out, std::vector<u8>(text.begin(), text.end()))) {
    std::fprintf(stderr, "cannot write %s\n", out.c_str());
    return 1;
  }
  // What it is next to the fits Kern has built in: the stall torque and the stiffness say most.
  std::printf("%s: servo %s (motor model %s)\n", out.c_str(), p.name.c_str(), p.motor.c_str());
  std::printf("  %-10s stall %.3f N*m, stiffness %.3f N*m/rad, damping %.4f N*m*s/rad, friction %.4f N*m, armature %.5f kg*m^2\n", p.name.c_str(), static_cast<double>(p.torque),
              static_cast<double>(p.stiffness), static_cast<double>(p.damping), static_cast<double>(p.friction), static_cast<double>(p.armature));
  for (const std::string_view name : game::servo_profile_names()) {
    game::ServoProfile k;
    if (!game::servo_profile_named(name, k) || name == "xl330") continue;
    std::printf("  %-10.*s stall %.3f N*m, stiffness %.3f N*m/rad, damping %.4f N*m*s/rad, friction %.4f N*m, armature %.5f kg*m^2\n", static_cast<int>(name.size()), name.data(),
                static_cast<double>(k.torque), static_cast<double>(k.stiffness), static_cast<double>(k.damping), static_cast<double>(k.friction), static_cast<double>(k.armature));
  }
  std::printf("train on it: kern_lehrer --task velocity --profil %s; check a network: --eval net.onnx --task velocity --profil %s\n", out.c_str(), out.c_str());
  return 0;
}

int calibrate(const Options& o) {
  game::ServoProfile start;
  if (!load_profile(o.profile, start)) return 1;
  std::vector<ServoLog> fit, held;
  if (!load_bench(o.calibrate, fit) || !load_bench(o.holdout, held)) return 1;
  const i32 threads = o.threads > 0 ? o.threads : max_of(1, static_cast<i32>(std::thread::hardware_concurrency()));
  std::printf("calibrating %s on %zu bench log(s), %zu held out, %d threads\n", start.name.c_str(), fit.size(), held.size(), threads);
  const CalibrationReport r = calibrate_servo(start, fit, held, o.iterations > 0 && o.iterations != 600 ? o.iterations : 80, o.seed, threads);
  std::printf("fit: %.3f -> %.3f mrad rms;  held out: %.3f -> %.3f mrad rms (%d simulations)\n", r.fit_rms_before * 1000, r.fit_rms * 1000,
              r.holdout_rms_before * 1000, r.holdout_rms * 1000, r.evaluations);
  print_profile(r.profile);
  const std::string out = o.out.empty() ? start.name + "_calibrated.json" : o.out;
  const std::string text = game::to_json(r.profile);
  write_file(out, std::vector<u8>(text.begin(), text.end()));
  std::printf("wrote %s\n", out.c_str());
  return 0;
}

int compare(const Options& o) {
  game::ServoProfile servo;
  if (!load_profile(o.profile, servo)) return 1;
  const std::vector<u8> bytes = read_file(o.compare);
  RobotLog log;
  std::string err;
  if (bytes.empty() || !parse_robot_log(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()), log, &err)) {
    std::fprintf(stderr, "cannot read the robot log %s: %s\n", o.compare.c_str(), err.c_str());
    return 1;
  }
  const LogDelta d = compare_robot_log(log, servo);
  std::printf("%s against the simulation (%s), %d ticks (%.2f s):\n", o.compare.c_str(), servo.name.c_str(), d.ticks, d.ticks * kControlDt);
  std::printf("  gyro %.4f rad/s  gravity %.4f  joints %.4f rad  joint speeds %.3f rad/s (rms)\n", d.gyro, d.gravity, d.joint_pos, d.joint_vel);
  static const char* names[kActions] = {"left_hip_yaw", "left_hip_roll", "left_hip_pitch", "left_knee", "left_ankle", "neck_pitch", "head_pitch",
                                        "head_yaw", "head_roll", "right_hip_yaw", "right_hip_roll", "right_hip_pitch", "right_knee", "right_ankle"};
  for (i32 j = 0; j < kActions; ++j) std::printf("    %-16s %.4f rad\n", names[j], d.joint_pos_each[j]);
  return 0;
}

// ---- --referenz: the Micro Duck as Kern simulates it (IST), for the comparison with Pollen's
// simulator (SOLL): tools/referenz, docs/referenzvergleich.md. Everything is written in the robot's
// real SI units - what Box3D holds, converted back at the one boundary (game::kWalkerScale).
void json_numbers(FILE* f, const f32* v, int n) {
  std::fputc('[', f);
  for (int i = 0; i < n; ++i) std::fprintf(f, "%s%.9g", i ? "," : "", static_cast<double>(v[i]));
  std::fputc(']', f);
}
void json_vec(FILE* f, Vec3 v) { const f32 a[3] = {v.x, v.y, v.z}; json_numbers(f, a, 3); }

struct ReferenzWorld {
  Renderer renderer;
  std::unique_ptr<game::GameWorld> world;
  game::Level level;
  game::ActorId duck = 0;
  /// `lift`: how far above its rest height the robot starts (m, real).
  /// `play`: with gear play, as the policies are trained (game::micro_duck_actors).
  explicit ReferenzWorld(bool rollers = false, f32 lift = 0, bool play = false) {
    renderer.set_headless();
    world = std::make_unique<game::GameWorld>(renderer);
    level.name = "Referenz";
    game::set_walker_world(level);
    level.world.ground = true;
    level.world.ground_friction = 1.0f;  // MJCF: the soles' friction 1 has priority over the floor
    duck = game::add_micro_duck(level, {0, 0, lift * game::kWalkerScale}, rollers, play);
    if (!referenz_warp_contacts()) game::use_cpu_mujoco_contacts(level);
    level.find(duck)->controller->autonomous = false;
    level.world.player = 0;
  }
  ~ReferenzWorld() { world.reset(); }
  bool start() { return world->start(level, game::SimMode::simulate); }
};

int referenz(const Options& o) {
  // --aktionen: each run of the reference (pollen_soll.py) with the actions its network gave, tick by
  // tick: Kern runs them open loop - no network, the same servo goals - and where the two simulations
  // go apart is the physics alone, not a policy that answers its own difference.
  std::map<std::string, std::vector<std::array<f32, 14>>> replay;
  if (!o.replay.empty()) {
    const std::vector<u8> bytes = read_file(o.replay);
    json::Value soll;
    if (bytes.empty() || !json::parse(std::string(bytes.begin(), bytes.end()), soll)) { std::fprintf(stderr, "cannot read %s\n", o.replay.c_str()); return 1; }
    for (const json::Value& run : soll["laeufe"].items()) {
      std::vector<std::array<f32, 14>>& actions = replay[run["name"].as_string()];
      for (const json::Value& tick : run["ticks"].items()) {
        std::array<f32, 14> a{};
        const json::Value& v = tick["aktion"];
        for (std::size_t j = 0; j < 14 && j < v.size(); ++j) a[j] = static_cast<f32>(v[j].as_number());
        actions.push_back(a);
      }
    }
  }
  FILE* f = std::fopen(o.referenz.c_str(), "wb");
  if (!f) { std::fprintf(stderr, "cannot write %s\n", o.referenz.c_str()); return 1; }
  const f32 S = game::kWalkerScale, S3 = S * S * S, S5 = S3 * S * S;
  std::fprintf(f, "{\n\"quelle\":\"kern\",\"einheiten\":\"SI\",\"skala\":%.9g,\"schritt_hz\":%.9g,\"substeps\":%d,\"kontroll_dt\":%.9g,\n",
               static_cast<double>(S), static_cast<double>(game::kWalkerStepHz), game::kWalkerSubsteps, static_cast<double>(kControlDt));
  // 1. The model at rest in its home pose, as Box3D holds it.
  {
    ReferenzWorld r;
    if (!r.start()) { std::fprintf(stderr, "the reference level does not start\n"); std::fclose(f); return 1; }
    Mat4 trunk;
    r.world->actor_matrix(r.duck, trunk);
    std::fprintf(f, "\"koerper\":[");
    bool first = true;
    for (const game::Actor& a : r.level.actors) {
      if (a.id < r.duck) continue;
      const physics::Body b = r.world->actor_body(a.id);
      f32 mass = 0, inertia[6] = {};
      Vec3 center;
      Mat4 m;
      if (!r.world->actor_matrix(a.id, m)) continue;
      const bool body = r.world->physics().mass_data(b, mass, center, inertia);
      std::fprintf(f, "%s\n{\"name\":\"%s\",\"id\":%u,\"eltern\":%u,\"koerper\":%s,\"position\":", first ? "" : ",", a.name.c_str(),
                   static_cast<unsigned>(a.id - r.duck), static_cast<unsigned>(a.parent ? a.parent - r.duck : 0), body ? "true" : "false");
      first = false;
      json_vec(f, (m.translation() - trunk.translation()) * (1 / S));
      if (body) {
        for (f32& k : inertia) k /= S5;
        std::fprintf(f, ",\"masse\":%.9g,\"schwerpunkt\":", static_cast<double>(mass / S3));
        json_vec(f, center * (1 / S));
        std::fprintf(f, ",\"traegheit\":");
        json_numbers(f, inertia, 6);
      }
      if (!a.joints.empty()) {
        const game::JointComponent& j = a.joints[0];
        std::fprintf(f, ",\"gelenk\":{\"ziel\":%u,\"achse\":", static_cast<unsigned>(j.target ? j.target - r.duck : 0));
        json_vec(f, j.axis);
        std::fprintf(f, ",\"anker\":");
        json_vec(f, j.anchor * (1 / S));
        std::fprintf(f, ",\"unten_grad\":%.9g,\"oben_grad\":%.9g,\"home_grad\":%.9g,\"armatur\":%.9g,\"servo\":%s,\"servo_invweight\":%.9g}",
                     static_cast<double>(j.lower), static_cast<double>(j.upper), static_cast<double>(j.reference), static_cast<double>(j.armature / S5),
                     j.servo ? "true" : "false", static_cast<double>(j.servo_invweight));
      }
      // What collides: the hulls of the link, relative to its position (world axes, home pose).
      bool any_hull = false;
      for (const game::ColliderComponent& c : a.colliders) {
        if (c.shape != game::ColliderShape::hull || c.points.empty()) continue;
        // (the contact law in real units: the level holds it at the walker scale, walker.cpp scaled())
        std::fprintf(f, "%s{\"reibung\":%.9g,\"weich\":{\"masse\":%.9g,\"steifigkeit\":%.9g,\"daempfung\":%.9g,\"impedanz\":[%.9g,%.9g,%.9g,%.9g,%.9g]},\"punkte\":[",
                     any_hull ? "," : ",\"formen\":[", static_cast<double>(c.friction), static_cast<double>(c.soft_mass / S3), static_cast<double>(c.soft_stiffness * S),
                     static_cast<double>(c.soft_damping * std::sqrt(S)), static_cast<double>(c.soft_impedance[0]), static_cast<double>(c.soft_impedance[1]),
                     static_cast<double>(c.soft_impedance[2] / S), static_cast<double>(c.soft_impedance[3]), static_cast<double>(c.soft_impedance[4]));
        any_hull = true;
        for (std::size_t k = 0; k < c.points.size(); ++k) {
          if (k) std::fputc(',', f);
          json_vec(f, c.points[k] * (1 / S));
        }
        std::fprintf(f, "]}");
      }
      if (any_hull) std::fputc(']', f);
      std::fputc('}', f);
    }
    std::fprintf(f, "],\n\"gelenke\":[");
    const auto joints = r.world->walker_joints(r.duck);
    for (std::size_t i = 0; i < joints.size(); ++i)
      std::fprintf(f, "%s{\"name\":\"%s\",\"winkel\":%.9g,\"unten\":%.9g,\"oben\":%.9g}", i ? "," : "", joints[i].name.c_str(), static_cast<double>(joints[i].angle),
                   static_cast<double>(joints[i].lower), static_cast<double>(joints[i].upper));
    const game::ServoProfile servo = game::xl330_profile();
    const game::ServoMotor* motor = game::servo_motor(servo.motor);
    std::fprintf(f, "],\n\"servo\":{\"steifigkeit\":%.9g,\"daempfung\":%.9g,\"reibung\":%.9g,\"moment\":%.9g,\"armatur\":%.9g,\"verzoegerung\":%.9g,"
                    "\"reibung_rate\":%.9g,\"reibung_impedanz\":%.9g},\n",
                 static_cast<double>(servo.stiffness), static_cast<double>(servo.damping), static_cast<double>(servo.friction), static_cast<double>(servo.torque),
                 static_cast<double>(servo.armature), static_cast<double>(servo.delay), static_cast<double>(motor ? motor->friction_rate : 0.0f),
                 static_cast<double>(motor ? motor->friction_impedance : 0.0f));
  }
  // 2. The policy alone: the same observations through Kern's inference (built in and, with
  //    --policies, read from the ONNX file), for onnxruntime to answer on the other side.
  {
    game::WalkerPolicy loaded;
    bool have = false;
    if (!o.policies.empty()) {
      const std::vector<u8> bytes = read_file(o.policies + "/velstand.onnx");
      std::string err;
      have = !bytes.empty() && game::parse_onnx_policy(Span<const u8>(bytes.data(), bytes.size()), loaded, &err);
      if (!have) { std::fprintf(stderr, "cannot read %s/velstand.onnx: %s\n", o.policies.c_str(), err.c_str()); std::fclose(f); return 1; }
    }
    std::fprintf(f, "\"policy\":[");
    u64 state = 0x9E3779B97F4A7C15ull;
    auto uniform = [&]() {  // (-1, 1), the same sequence everywhere
      state = state * 6364136223846793005ull + 1442695040888963407ull;
      return static_cast<f32>(static_cast<double>(state >> 11) / 9007199254740992.0 * 2 - 1);
    };
    for (int n = 0; n < 64; ++n) {
      f32 obs[61], act[14], act2[14];
      for (int i = 0; i < 61; ++i) obs[i] = (n == 0 ? 0.0f : uniform()) * (i >= 20 && i < 34 ? 4.0f : 1.0f);  // joint speeds reach further
      game::micro_duck_policy(obs, act);
      std::fprintf(f, "%s\n{\"beobachtung\":", n ? "," : "");
      json_numbers(f, obs, 61);
      std::fprintf(f, ",\"aktion\":");
      json_numbers(f, act, 14);
      if (have) {
        loaded.run(obs, act2);
        std::fprintf(f, ",\"aktion_onnx\":");
        json_numbers(f, act2, 14);
      }
      std::fputc('}', f);
    }
    std::fprintf(f, "],\n");
  }
  // 3. The whole robot on its policy, as trained (velstand, action scale 1): what it does at a command.
  struct Lauf { const char* name; f32 vx, vy, wz, seconds; bool rollers = false; const char* skill = nullptr; f32 skill_at = 0; bool play = false; bool studio = false; };
  // How far a run's numbers move by themselves (tools/referenz/pollen_soll.py STREUUNG): the standing
  // robot started a little higher, 8 times, in steps of 0.1 mm.
  constexpr int kScatterRuns = 8;
  constexpr f32 kScatterStep = 1e-4f;
  // ("home": no policy - the servos hold the home pose, the robot stands on its motors alone)
  const Lauf laeufe[] = {{"home", 0, 0, 0, 4}, {"stehen", 0, 0, 0, 8}, {"vor_0.2", 0.2f, 0, 0, 10}, {"vor_0.4", 0.4f, 0, 0, 10}, {"drehen_1.0", 0, 0, 1.0f, 8},
                         // (on its roller skates, roller.onnx at the manifest's action scale: only with --policies; at full
                         // stick on wheels - [pad_roller] vx_max - as tools/referenz/pollen_soll.py says why)
                         {"rollen_0.6", 0.6f, 0, 0, 8, true},
                         // (one of its one-shot moves: it stands a second, then picks from the ground - alpha_ground_pick.onnx)
                         {"aufheben", 0, 0, 0, 6, false, "pick", 1.0f},
                         // (with gear play at every servo, as the policies are trained: Pollen's scene_backlash.xml)
                         {"home_spiel", 0, 0, 0, 4, false, nullptr, 0, true}, {"stehen_spiel", 0, 0, 0, 8, false, nullptr, 0, true},
                         {"vor_0.4_spiel", 0.4f, 0, 0, 10, false, nullptr, 0, true}, {"drehen_1.0_spiel", 0, 0, 1.0f, 8, false, nullptr, 0, true},
                         // (the pick with gear play, as that policy is trained: how low the beak gets on the robot as it is)
                         {"aufheben_spiel", 0, 0, 0, 6, false, "pick", 1.0f, true},
                         // (backwards, as the autonomy steps back from a ball it lost sight of)
                         {"rueck_0.2", -0.2f, 0, 0, 8}, {"rueck_0.2_spiel", -0.2f, 0, 0, 8, false, nullptr, 0, true},
                         // (fed as the game and the robot feed it - the Studio's duck: the command through robotd's EMA,
                         // the joint speeds one tick old as in training, the IMU as it is; pollen_soll.py does the same)
                         {"vor_0.4_studio", 0.4f, 0, 0, 10, false, nullptr, 0, false, true},
                         {"drehen_1.0_studio", 0, 0, 1.0f, 8, false, nullptr, 0, false, true}};
  f32 rest_height[2] = {0, 0};  // the trunk at rest: on its soles, on its skates
  for (int k = 0; k < 2; ++k) {
    if (k == 1 && !game::walker_policy("roller.onnx")) continue;
    ReferenzWorld rest(k == 1);
    if (!rest.start()) { std::fclose(f); return 1; }
    game::GameWorld::WalkerProbe p;
    rest.world->walker_probe(rest.duck, p);
    rest_height[k] = p.position.z;
  }
  std::fprintf(f, "\"laeufe\":[");
  bool first_run = true;
  for (const Lauf& l : laeufe) {
    if (l.rollers && !game::walker_policy("roller.onnx")) continue;
    if (l.skill && !game::walker_policy("alpha_ground_pick.onnx")) continue;
    // The start of scripts/infer_policy.py, as tools/referenz/pollen_soll.py has it: the trunk at
    // 0.125 m (0.1385 m on the skates) in the home pose, a few millimetres above where it stands.
    ReferenzWorld r(l.rollers, (l.rollers ? 0.1385f : 0.125f) - rest_height[l.rollers ? 1 : 0], l.play);
    if (!r.start()) { std::fclose(f); return 1; }
    game::GameWorld& w = *r.world;
    const bool home = std::strncmp(l.name, "home", 4) == 0;
    const f32 zero[14] = {};
    const auto actions = replay.find(l.name);
    const bool open_loop = !o.replay.empty();
    if (open_loop && actions == replay.end()) continue;  // (a run the reference does not have)
    if (home || open_loop) {
      w.set_walker_external(r.duck, true);
      w.set_walker_action(r.duck, zero);
    }
    // The policy is fed as the script feeds it: the command at once, the joint speeds of this tick.
    // (A "_studio" run is fed as the Studio's duck is.)
    if (!l.studio) w.set_walker_script_timing(r.duck, true);
    w.walker_command(r.duck, l.vx, l.vy, l.wz, 0);
    // The head is held straight, as in the reference: the robot's daemon looks around when it has
    // stood still for a while (GameWorld::idle_walker) - Pollen's simulator has no such thing, and
    // its glances would be counted as joint motion of the standing robot.
    w.walker_look(r.duck, 0, 0, 0, 0);
    // The soles on the floor (docs/referenzvergleich.md, foot contact): the two ankle links carry them.
    physics::Body foot[2];
    Quat foot_start[2];
    for (const game::Actor& a : r.level.actors) {
      const int side = a.name == "left_ankle" ? 0 : a.name == "right_ankle" ? 1 : -1;
      if (side < 0 || a.id < r.duck) continue;
      foot[side] = w.actor_body(a.id);
      foot_start[side] = w.physics().pose(foot[side]).rotation;
    }
    // What carries the robot on the floor, link by link (named after its servo joint, the trunk
    // "trunk"; the beak's lower half is the head's in Pollen's model: "head_roll"), as
    // tools/referenz/pollen_soll.py names MuJoCo's bodies: where a fallen robot lies.
    std::vector<std::pair<std::string, physics::Body>> links;
    for (const game::Actor& a : r.level.actors) {
      if (a.id < r.duck) continue;
      static const char* const kServos[] = {"left_hip_yaw", "left_hip_roll", "left_hip_pitch", "left_knee", "left_ankle", "neck_pitch", "head_pitch",
                                            "head_yaw", "head_roll", "right_hip_yaw", "right_hip_roll", "right_hip_pitch", "right_knee", "right_ankle"};
      const bool servo = std::any_of(std::begin(kServos), std::end(kServos), [&](const char* n) { return a.name == n; });
      if (a.id == r.duck) links.push_back({"trunk", w.actor_body(a.id)});
      else if (servo) links.push_back({a.name, w.actor_body(a.id)});
      else if (a.name == "mouth") links.push_back({"head_roll", w.actor_body(a.id)});
    }
    const f32 sub_step = 1.0f / (game::kWalkerStepHz * static_cast<f32>(game::kWalkerSubsteps));
    std::fprintf(f, "%s\n{\"name\":\"%s\",\"kommando\":[%.9g,%.9g,%.9g],\"ticks\":[", first_run ? "" : ",", l.name, static_cast<double>(l.vx), static_cast<double>(l.vy),
                 static_cast<double>(l.wz));
    first_run = false;
    const int ticks = static_cast<int>(std::lround(l.seconds / kControlDt));
    const int skill_tick = l.skill ? static_cast<int>(std::lround(l.skill_at / kControlDt)) : -1;
    for (int t = 0; t < ticks; ++t) {
      if (t == skill_tick) {
        const std::string refused = w.walker_skill(r.duck, l.skill);
        if (!refused.empty()) { std::fprintf(stderr, "%s: %s\n", l.name, refused.c_str()); std::fclose(f); return 1; }
      }
      if (open_loop) w.set_walker_action(r.duck, t < static_cast<int>(actions->second.size()) ? actions->second[t].data() : zero);
      int guard = 0;
      do { w.step_once(); } while (!w.walker_tick_due(r.duck) && ++guard < 64);
      game::GameWorld::WalkerProbe p;
      f32 obs[61] = {};
      w.walker_probe(r.duck, p);
      w.walker_last_observation(r.duck, obs);
      const f32 q[4] = {p.rotation.w, p.rotation.x, p.rotation.y, p.rotation.z};
      std::fprintf(f, "%s\n{\"p\":", t ? "," : "");
      json_vec(f, p.position);
      std::fprintf(f, ",\"q\":");
      json_numbers(f, q, 4);
      std::fprintf(f, ",\"v\":");
      json_vec(f, p.velocity);
      std::fprintf(f, ",\"w\":");
      json_vec(f, p.spin);
      std::fprintf(f, ",\"schnabel\":");
      json_vec(f, p.beak);
      if (l.play) {
        std::fprintf(f, ",\"spiel\":");
        json_numbers(f, p.play, 14);
      }
      std::fprintf(f, ",\"gelenk\":");
      json_numbers(f, p.joint, 14);
      std::fprintf(f, ",\"tempo\":");
      json_numbers(f, p.joint_speed, 14);
      std::fprintf(f, ",\"aktion\":");
      json_numbers(f, p.action, 14);
      std::fprintf(f, ",\"obs\":");
      json_numbers(f, obs, 61);
      // The servos in this tick's last step, as tools/referenz/pollen_soll.py records BAM's.
      std::fprintf(f, ",\"moment\":");
      json_numbers(f, p.servo_motor, 14);
      std::fprintf(f, ",\"servo\":{\"tm\":");
      json_numbers(f, p.servo_motor_before, 14);
      std::fprintf(f, ",\"te\":");
      json_numbers(f, p.servo_load, 14);
      std::fprintf(f, ",\"dq\":");
      json_numbers(f, p.servo_speed, 14);
      std::fprintf(f, ",\"reibung\":");
      json_numbers(f, p.servo_friction, 14);
      std::fprintf(f, "},\"reibkraft\":");
      json_numbers(f, p.servo_friction_given, 14);
      std::map<std::string, f32> carried;
      std::map<std::string, int> carrying;
      for (const auto& link : links) {
        std::vector<physics::ContactPoint> points;
        if (link.second.valid()) w.physics().contact_points(link.second, points);
        for (const physics::ContactPoint& c : points) {
          if (std::fabs(c.normal.z) < 0.7f || c.point.z > 0.005f * S) continue;  // the floor, not another link
          const f32 force = c.step_impulse / (sub_step * static_cast<f32>(game::kWalkerSubsteps)) / S3;
          if (!(force > 0)) continue;
          carried[link.first] += force;
          ++carrying[link.first];
        }
      }
      std::fprintf(f, ",\"boden_glieder\":{");
      bool first_link = true;
      for (const auto& c : carried) {
        std::fprintf(f, "%s\"%s\":%.6g", first_link ? "" : ",", c.first.c_str(), static_cast<double>(c.second));
        first_link = false;
      }
      std::fprintf(f, "},\"boden_punkte\":{");
      first_link = true;
      for (const auto& c : carrying) {
        std::fprintf(f, "%s\"%s\":%d", first_link ? "" : ",", c.first.c_str(), c.second);
        first_link = false;
      }
      std::fprintf(f, "}");
      std::fprintf(f, ",\"fuss\":[%d,%d],\"kontakt\":[", p.foot_contact[0] ? 1 : 0, p.foot_contact[1] ? 1 : 0);
      // Each sole's contact points with the floor after this tick's last sub-step: where they are on
      // the sole (the link's frame of the home pose, real metres) and what each carries (N, real:
      // the normal impulse of the whole step over its time, as MuJoCo's force is one per step;
      // force scales with S^3).
      for (int side = 0; side < 2; ++side) {
        std::vector<physics::ContactPoint> points;
        if (foot[side].valid()) w.physics().contact_points(foot[side], points);
        const physics::Pose pose = w.physics().pose(foot[side]);
        const Quat inv{-pose.rotation.x, -pose.rotation.y, -pose.rotation.z, pose.rotation.w};
        std::fprintf(f, "%s{\"punkte\":[", side ? "," : "");
        bool first_point = true;
        for (const physics::ContactPoint& c : points) {
          if (std::fabs(c.normal.z) < 0.7f || c.point.z > 0.005f * S) continue;  // the floor, not another link
          const Vec3 local = foot_start[side].rotate(inv.rotate(c.point - pose.position)) * (1 / S);
          std::fprintf(f, "%s[%.9g,%.9g,%.9g,%.9g,%.9g]", first_point ? "" : ",", static_cast<double>(local.x), static_cast<double>(local.y), static_cast<double>(local.z),
                       static_cast<double>(c.step_impulse / (sub_step * static_cast<f32>(game::kWalkerSubsteps)) / S3), static_cast<double>(c.separation / S));
          first_point = false;
        }
        std::fprintf(f, "]}");
      }
      std::fprintf(f, "]}");
    }
    std::fprintf(f, "]}");
  }
  std::fprintf(f, "]");
  // 3a. How far a run's numbers move by themselves: the standing robot from other start heights.
  std::fprintf(f, ",\n\"streuung\":{");
  bool first_scatter = true;
  for (const Lauf& l : laeufe) {
    // (and backwards at 0.2 m/s: Pollen's policy does not walk on that command, the robot stands there too;
    // and turning on the spot, whose drift is the feet's stick and slip - tools/referenz/pollen_soll.py STREUUNG)
    static const char* const kScatter[] = {"stehen", "stehen_spiel", "rueck_0.2", "rueck_0.2_spiel", "drehen_1.0", "drehen_1.0_spiel"};
    if (std::none_of(std::begin(kScatter), std::end(kScatter), [&](const char* n) { return std::strcmp(l.name, n) == 0; })) continue;
    if (!o.replay.empty()) break;  // (open loop: the runs only)
    std::fprintf(f, "%s\n\"%s\":[", first_scatter ? "" : ",", l.name);
    first_scatter = false;
    for (int k = 1; k <= kScatterRuns; ++k) {
      const f32 lift = kScatterStep * static_cast<f32>(k);
      ReferenzWorld r(false, 0.125f + lift - rest_height[0], l.play);
      if (!r.start()) { std::fclose(f); return 1; }
      game::GameWorld& w = *r.world;
      w.set_walker_script_timing(r.duck, true);
      w.walker_command(r.duck, l.vx, l.vy, l.wz, 0);
      w.walker_look(r.duck, 0, 0, 0, 0);
      std::fprintf(f, "%s\n{\"anheben\":%.9g,\"ticks\":[", k > 1 ? "," : "", static_cast<double>(lift));
      const int ticks = static_cast<int>(std::lround(l.seconds / kControlDt));
      for (int t = 0; t < ticks; ++t) {
        int guard = 0;
        do { w.step_once(); } while (!w.walker_tick_due(r.duck) && ++guard < 64);
        game::GameWorld::WalkerProbe p;
        w.walker_probe(r.duck, p);
        const f32 q[4] = {p.rotation.w, p.rotation.x, p.rotation.y, p.rotation.z};
        std::fprintf(f, "%s{\"p\":", t ? "," : "");
        json_vec(f, p.position);
        std::fprintf(f, ",\"q\":");
        json_numbers(f, q, 4);
        std::fprintf(f, ",\"v\":");
        json_vec(f, p.velocity);
        std::fprintf(f, ",\"w\":");
        json_vec(f, p.spin);
        std::fprintf(f, ",\"gelenk\":");
        json_numbers(f, p.joint, 14);
        std::fprintf(f, ",\"tempo\":");
        json_numbers(f, p.joint_speed, 14);
        std::fprintf(f, ",\"aktion\":");
        json_numbers(f, p.action, 14);
        std::fputc('}', f);
      }
      std::fprintf(f, "]}");
    }
    std::fprintf(f, "]");
  }
  std::fprintf(f, "}");
  // 3b. One sole on the bench (tools/referenz/pollen_soll.py: SOHLE, the same numbers): the left
  // sole alone under half the robot's weight, at rest for a second, then turned by a torque about
  // the vertical that grows by 0.02 N*m per second. What holds a foot against turning - which
  // points carry it and how far apart - without the robot's gait deciding where it stands.
  // Then the same again with a force along x at the height of the floor instead (no tipping moment),
  // growing by 0.5 N per second: how the sole gives way sideways.
  // Both with the points CPU MuJoCo picks ("sohle", "sohle_schieben") and with those MuJoCo Warp picks,
  // the simulator Pollen trains in ("sohle_warp", "sohle_schieben_warp"; the SOLL steps that bench in
  // MuJoCo Warp itself).
  for (int bench = 0; bench < 4; ++bench) {
    const bool push = bench % 2 == 1, warp = bench >= 2;
    const f32 S4 = S3 * S;
    const f32 mass = 0.37f, inertia = 2e-4f, rest = 1.0f, ramp = push ? 0.5f : 0.02f, seconds = 6.0f;
    const Vec3 com_over_sole{0.007f, -0.016f, 0.030f};  // above the sole's lowest point (real metres)
    Renderer renderer;
    renderer.set_headless();
    game::GameWorld world(renderer);
    game::Level level;
    level.name = "Sohle";
    game::set_walker_world(level);
    level.world.ground = true;
    level.world.ground_friction = 1.0f;
    level.world.player = 0;
    game::Actor sole;
    sole.name = "Sohle";
    f32 lowest = 0;
    for (const game::Actor& a : game::micro_duck_actors(false, false))
      if (a.name == "left_ankle")
        for (const game::ColliderComponent& c : a.colliders)
          if (c.friction > 0) {
            sole.colliders.push_back(c);
            sole.colliders.back().impact_sound = "";
            // The contact law's point mass is the body's (MuJoCo: 1 / body_invweight0, for a free
            // body its mass) - here the bench's weight, not the robot's leg.
            if (c.soft_mass > 0) sole.colliders.back().soft_mass = mass * S3;
            for (const Vec3& q : c.points) lowest = min_of(lowest, q.z);
          }
    sole.transform.position = {0, 0, -lowest + 0.0005f * S};
    sole.body = game::BodyComponent{};
    sole.body->mass = mass * S3;
    sole.body->center_of_mass = Vec3{com_over_sole.x * S, com_over_sole.y * S, lowest + com_over_sole.z * S};
    sole.body->inertia[0] = sole.body->inertia[1] = sole.body->inertia[2] = inertia * S5;
    sole.body->angular_damping = 0;
    sole.body->allow_sleep = false;
    sole.body->impact_sound = "";
    sole.id = level.next_id;
    const game::ActorId id = sole.id;
    level.add(std::move(sole));
    if (!warp) game::use_cpu_mujoco_contacts(level);
    if (!world.start(level, game::SimMode::simulate)) { std::fprintf(stderr, "the sole bench does not start\n"); std::fclose(f); return 1; }
    const physics::Body body = world.actor_body(id);
    const f32 sub_step = 1.0f / (game::kWalkerStepHz * static_cast<f32>(game::kWalkerSubsteps));
    const f32 dt = 1.0f / (game::kWalkerStepHz * std::sqrt(S));  // one step, real seconds
    std::fprintf(f, ",\n\"%s%s\":{\"masse\":%.9g,\"traegheit\":%.9g,\"ruhe\":%.9g,\"rampe\":%.9g,\"ticks\":[", push ? "sohle_schieben" : "sohle", warp ? "_warp" : "",
                 static_cast<double>(mass), static_cast<double>(inertia), static_cast<double>(rest), static_cast<double>(ramp));
    const int steps = static_cast<int>(std::lround(seconds / dt));
    for (int n = 0; n < steps; ++n) {
      const f32 t = static_cast<f32>(n) * dt;
      const f32 torque = t < rest ? 0.0f : ramp * (t - rest);  // (pushing: the force, N)
      if (push) {
        const physics::Pose before = world.physics().pose(body);
        const Vec3 centre = before.position + before.rotation.rotate(Vec3{com_over_sole.x * S, com_over_sole.y * S, lowest + com_over_sole.z * S});
        world.physics().apply_force(body, {torque * S3, 0, 0}, {centre.x, centre.y, 0});
      } else {
        world.physics().apply_torque(body, {0, 0, torque * S4});
      }
      world.step_once();
      const physics::Pose pose = world.physics().pose(body);
      const Quat q = pose.rotation;
      const f32 yaw = std::atan2(2 * (q.w * q.z + q.x * q.y), 1 - 2 * (q.y * q.y + q.z * q.z));
      std::vector<physics::ContactPoint> points;
      world.physics().contact_points(body, points);
      std::fprintf(f, "%s\n{\"t\":%.9g,\"moment\":%.9g,\"gier\":%.9g,\"x\":%.9g,\"punkte\":[", n ? "," : "", static_cast<double>(t + dt), static_cast<double>(torque),
                   static_cast<double>(yaw), static_cast<double>(pose.position.x / S));
      bool first_point = true;
      for (const physics::ContactPoint& c : points) {
        const Vec3 local = (c.point - pose.position) * (1 / S);  // world axes, relative to the body: it only turns about the vertical
        std::fprintf(f, "%s[%.9g,%.9g,%.9g,%.9g,%.9g]", first_point ? "" : ",", static_cast<double>(local.x), static_cast<double>(local.y), static_cast<double>(local.z),
                     static_cast<double>(c.step_impulse / (sub_step * static_cast<f32>(game::kWalkerSubsteps)) / S3), static_cast<double>(c.separation / S));
        first_point = false;
      }
      std::fprintf(f, "]}");
    }
    std::fprintf(f, "]}");
  }
  // 4. One servo on the bench: the reference's commands (--pruefstand, bench logs) replayed on Kern's
  //    rig through the servo law the robot runs on (lehrer::simulate_servo).
  if (!o.pruefstand.empty()) {
    std::vector<ServoLog> logs;
    if (!load_bench(o.pruefstand, logs)) { std::fclose(f); return 1; }
    std::fprintf(f, ",\n\"pruefstand\":[");
    for (std::size_t i = 0; i < logs.size(); ++i) {
      // The servo by the log's name: pruefstand_hd1910_<run>.csv is the HD-1910's
      // (tools/referenz/hd1910_soll.py), every other the robot's XL330 (pollen_soll.py).
      const std::string base = logs[i].name.substr(logs[i].name.find_last_of('/') + 1);
      game::ServoProfile servo = base.rfind("pruefstand_hd1910_", 0) == 0 ? game::hd1910_profile() : game::xl330_profile();
      servo.delay = 0;  // (the bench is the motor alone: the reference's commands arrive as they are logged)
      const std::vector<f32> angle = simulate_servo(servo, logs[i]);
      std::fprintf(f, "%s\n{\"datei\":\"%s\",\"winkel\":", i ? "," : "", logs[i].name.c_str());
      json_numbers(f, angle.data(), static_cast<int>(angle.size()));
      std::fputc('}', f);
    }
    std::fprintf(f, "]");
  }
  std::fprintf(f, "\n}\n");
  if (std::fclose(f) != 0) { std::fprintf(stderr, "cannot write %s\n", o.referenz.c_str()); return 1; }
  std::printf("wrote %s\n", o.referenz.c_str());
  return 0;
}

int demo_search(const Options& o) {
  const i32 threads = o.threads > 0 ? o.threads : max_of(1, static_cast<i32>(std::thread::hardware_concurrency()));
  const i32 gens = o.iterations > 0 && o.iterations != 600 ? o.iterations : 120;
  std::printf("searching the jump's demonstration: CMA-ES, %d generations, %d threads\n", gens, threads);
  JumpDemo start;
  if (!o.demo.empty() && !load_demo(o.demo, start)) return 1;
  const JumpDemo d = search_jump_demo(gens, o.seed, threads, o.demo.empty() ? nullptr : &start, [](i32 g, f32 score, const JumpReport& r) {
    std::printf("gen %4d  score %6.1f | clean: up %.1f mm, rose %.1f mm, flight %.0f ms, tilt %.0f deg, %s\n", g, score, r.height_mm, r.rise_mm, r.flight_s * 1000, r.tilt_deg,
                r.falls ? "fell" : r.jumps ? "a real jump" : "no real jump");
    std::fflush(stdout);
  });
  const std::string text = to_json(d);
  write_file(o.demo_search, std::vector<u8>(text.begin(), text.end()));
  print_report("the demonstration", evaluate_jump_demo(d, 10, 1000));
  std::printf("wrote %s\n", o.demo_search.c_str());
  return 0;
}

int demo_check(const Options& o) {
  JumpDemo d;
  if (!load_demo(o.demo_check, d)) return 1;
  print_report("the demonstration (clean)", evaluate_jump_demo(d, o.episodes, 1000));
  print_report("the demonstration (randomised)", evaluate_jump_demo(d, o.episodes, 5000, true));
  std::printf("score over 10 episodes (1 clean, 9 randomised): %.1f\n", score_jump_demo(d, 10, 100));
  return 0;
}

void print_play(const char* what, const PlayReport& r) {
  std::printf("%s: ball kicked away %d of %d (%.1f s), sock picked up %d / carried off and spat out %d of %d (%.1f s; %d of %d picks held), fell %d of %d\n",
              what, r.kicked, r.ball_episodes, r.ball_seconds, r.picked, r.delivered, r.sock_episodes, r.sock_seconds, r.picks_held, r.pick_attempts,
              r.falls, r.episodes);
}

/// --spielen-pruefen vorbild|play.onnx: how the demonstration or a play network does.
int play_check(const Options& o) {
  const i32 threads = o.threads > 0 ? o.threads : max_of(1, static_cast<i32>(std::thread::hardware_concurrency()));
  const ParallelFor pool = thread_pool(threads);
  if (o.play_eval == "vorbild") {
    print_play("the demonstration (clean)", evaluate_play(nullptr, nullptr, o.episodes, 1000, false, pool));
    print_play("the demonstration (randomised)", evaluate_play(nullptr, nullptr, o.episodes, 5000, true, pool));
    return 0;
  }
  game::WalkerPolicy p;
  std::string err;
  const std::vector<u8> bytes = read_file(o.play_eval);
  if (bytes.empty() || !game::parse_onnx_policy(Span<const u8>(bytes.data(), bytes.size()), p, &err)) {
    std::fprintf(stderr, "cannot read %s: %s\n", o.play_eval.c_str(), err.c_str());
    return 1;
  }
  print_play((o.play_eval + " (clean)").c_str(), evaluate_play(act_onnx, &p, o.episodes, 1000, false, pool));
  print_play((o.play_eval + " (randomised)").c_str(), evaluate_play(act_onnx, &p, o.episodes, 5000, true, pool));
  return 0;
}

/// --spielen-spur [--seed N] [--randomized] [--netz play.onnx]: one episode, decision by decision (the
/// demonstration drives; with --netz the network does, and the line shows both answers).
int play_trace(const Options& o) {
  PlayEnv env(1000 + o.seed, o.randomized != 0);
  env.reset();
  // --netz play.onnx: the network drives; the line shows the demonstration's answer, then the network's.
  game::WalkerPolicy net;
  bool has_net = false;
  if (!o.play_net.empty()) {
    std::string err;
    const std::vector<u8> bytes = read_file(o.play_net);
    if (bytes.empty() || !game::parse_onnx_policy(Span<const u8>(bytes.data(), bytes.size()), net, &err)) {
      std::fprintf(stderr, "cannot read %s: %s\n", o.play_net.c_str(), err.c_str());
      return 1;
    }
    has_net = true;
  }
  for (;;) {
    f32 a[kPlayActions], n[kPlayActions];
    env.teacher(a);
    if (has_net) act_onnx(&net, env.observation(), n);
    const f32* ob = env.observation();
    const f32* q = env.critic() + kPlayObs;
    std::printf("ball %d (%+.2f %+.2f) true (%+.2f %+.2f) | sock %d (%+.2f %+.2f) true (%+.2f %+.2f) | foot %+.3f %+.3f hold %.0f pick %.0f/%.2f kick %.0f carry %.2f | a",
                static_cast<int>(ob[0]), ob[1], ob[2], q[1], q[2], static_cast<int>(ob[4]), ob[5], ob[6], q[4], q[5], ob[8], ob[9], ob[10], ob[13], ob[15], ob[14], ob[19]);
    for (f32 v : a) std::printf(" %+.2f", v);
    if (has_net) {
      std::printf(" | net");
      for (f32 v : n) std::printf(" %+.2f", v);
    }
    std::printf(" still %.2f walking %+.2f", env.observation()[21], env.observation()[22]);
    game::GameWorld::WalkerProbe wp;
    env.world().walker_probe(env.duck(), wp);
    std::printf(" | moved %.3f body %d %s/%s grav %.2f", env.sock_moved(), wp.body_contact ? 1 : 0, env.world().walker_driving(env.duck()).c_str(), env.world().walker_state(env.duck()).c_str(), wp.gravity.z);
    std::printf("\n");
    const Env::Step s = env.step(has_net ? n : a);
    if (s.terminal || s.timeout) break;
  }
  const PlayEnv::Outcome& r = env.outcome();
  std::printf("ball %d kicked %d | sock %d picked %d delivered %d | fell %d after %.1f s\n", r.has_ball, r.kicked, r.has_sock, r.picked, r.delivered, r.fell, r.seconds);
  return 0;
}

/// --spielen [--nachahmen 12] [--episoden 32]: the play network, imitating the demonstration (DAgger).
int play_train(const Options& o) {
  const i32 threads = o.threads > 0 ? o.threads : max_of(1, static_cast<i32>(std::thread::hardware_concurrency()));
  const ParallelFor pool = thread_pool(threads);
  std::unique_ptr<Ppo> learner = make_play_learner(o.seed);
  const i32 rounds = o.rounds > 0 ? o.rounds : 8, episodes = o.round_episodes > 0 ? o.round_episodes : 64;
  const std::string out = o.out.empty() || o.out == "jump.onnx" ? "play.onnx" : o.out;
  std::printf("the play network: imitating the demonstration, %d rounds of %d episodes, %d threads\n", rounds, episodes, threads);
  const auto t0 = std::chrono::steady_clock::now();
  const BiteSpot bite = bite_spot(pool);
  std::printf("  the bite, measured in this physics: the sock %.1f cm ahead, %+.1f cm left (%d places around it held)\n", bite.ahead * 100, bite.left * 100, bite.kept);
  std::fflush(stdout);
  imitate_play(*learner, rounds, episodes, o.seed, pool, [&](i32 round, const PlayImitationReport& r) {
    std::printf("  round %d (%.0f s): %d samples, error %.5f | ", round, std::chrono::duration<f64>(std::chrono::steady_clock::now() - t0).count(), r.samples, r.mse);
    print_play("the network (clean robot)", r.student);
    const std::vector<u8> onnx = export_onnx(learner->actor(), learner->actor_normalizer(), play_metadata());
    write_file(out, onnx);
    // (every round kept as well: the round to take is chosen afterwards, by --spielen-pruefen)
    const std::string stem = out.size() > 5 && out.substr(out.size() - 5) == ".onnx" ? out.substr(0, out.size() - 5) : out;
    write_file(stem + "_runde" + std::to_string(round + 1) + ".onnx", onnx);
    if (!o.checkpoint.empty()) write_file(o.checkpoint, learner->save());
    std::fflush(stdout);
  });
  std::printf("wrote %s\n", out.c_str());
  return 0;
}

/// --spielen-ueben play.onnx: the imitated network practises on its own (PPO): rewarded only for what
/// works - toward the target, the sock up and still in the beak, carried off, put down; the ball
/// kicked away; a fall costs. Where it bites, how it stands, it finds where it really works.
int play_practice(const Options& o) {
  const i32 threads = o.threads > 0 ? o.threads : max_of(1, static_cast<i32>(std::thread::hardware_concurrency()));
  const i32 envs = o.envs > 0 ? o.envs : 16 * threads, per_worker = max_of(1, envs / threads);
  const i32 iterations = o.iterations > 0 && o.iterations != 600 ? o.iterations : 300;
  const std::string out = o.out.empty() || o.out == "jump.onnx" ? "play_geuebt.onnx" : o.out;
  const std::string stem = out.size() > 5 && out.substr(out.size() - 5) == ".onnx" ? out.substr(0, out.size() - 5) : out;
  game::WalkerPolicy start;
  std::string err;
  const std::vector<u8> bytes = read_file(o.play_practice);
  if (bytes.empty() || !game::parse_onnx_policy(Span<const u8>(bytes.data(), bytes.size()), start, &err)) {
    std::fprintf(stderr, "cannot read %s: %s\n", o.play_practice.c_str(), err.c_str());
    return 1;
  }
  std::unique_ptr<Ppo> learner = make_play_learner(o.seed);
  if (!learner->warm_start(start.dims, start.weights, start.biases, start.mean, start.div, {})) {
    std::fprintf(stderr, "%s does not fit the play network\n", o.play_practice.c_str());
    return 1;
  }
  Ppo& ppo = *learner;
  ppo.set_stddev(o.practice_std > 0 ? o.practice_std : 0.1f);
  ThreadBackend backend(threads, per_worker, o.seed, [](i32 first, i32 count, u64 seed) {
    std::vector<std::unique_ptr<Env>> v;
    for (i32 i = 0; i < count; ++i) {
      auto e = std::make_unique<PlayEnv>(seed * 1000003ull + static_cast<u64>(first + i), (first + i) % 2 == 1);  // half clean, half varied
      e->reset();
      v.push_back(std::move(e));
    }
    return v;
  });
  const BiteSpot bite = bite_spot(backend.update_parallel());
  (void)bite;
  constexpr i32 kCriticWarmup = 20;  // the critic learns the returns before the actor moves
  std::printf("practising %s: %d envs on %d threads, %d iterations\n", o.play_practice.c_str(), per_worker * threads, threads, iterations);
  const auto t0 = std::chrono::steady_clock::now();
  for (i32 it = 1; it <= iterations; ++it) {
    ppo.set_actor_frozen(it <= kCriticWarmup);
    const IterationStats s = train_iteration(ppo, backend);
    std::printf("it %4d %6.0f s  return %7.3f  len %6.1f  value %7.4f  std %.3f\n", it, std::chrono::duration<f64>(std::chrono::steady_clock::now() - t0).count(),
                s.mean_return, s.mean_length, s.value_loss, s.mean_std);
    if (it % 20 == 0 || it == iterations) {
      game::WalkerPolicy p;
      const std::vector<u8> onnx = export_onnx(ppo.actor(), ppo.actor_normalizer(), play_metadata());
      game::parse_onnx_policy(Span<const u8>(onnx.data(), onnx.size()), p, &err);
      print_play("  the network (clean robot)", evaluate_play(act_onnx, &p, 16, 99991, false, backend.update_parallel()));
      char name[32];
      std::snprintf(name, sizeof name, "_it%04d.onnx", it);
      write_file(stem + name, onnx);
      write_file(out, onnx);
    }
    std::fflush(stdout);
  }
  std::printf("wrote %s\n", out.c_str());
  return 0;
}

int examples(const Options& o) {
  const game::ServoProfile p = game::xl330_profile();
  auto bench = [&](const char* name, ServoLoad load, int kind) {
    ServoLog l;
    l.load = load;
    for (int i = 0; i < 480; ++i) {
      const f32 t = static_cast<f32>(i) * 0.005f;
      l.time.push_back(t);
      l.target.push_back(kind == 0 ? ((i / 80) % 2 ? 0.5f : -0.5f) : 0.5f * kern::dm::sin(6.2831853f * (0.5f + 0.6f * t) * t));
      l.angle.push_back(0);
    }
    l.angle = simulate_servo(p, l);
    const std::string text = servo_log_csv(l);
    write_file(o.examples + "/" + name, std::vector<u8>(text.begin(), text.end()));
  };
  bench("servo_steps.csv", {0.05f, 0.05f, 1e-5f, true}, 0);
  bench("servo_chirp.csv", {0.12f, 0.06f, 3e-5f, true}, 1);
  const std::string robot = robot_log_csv(simulated_robot_log(p, 250));
  write_file(o.examples + "/robot.csv", std::vector<u8>(robot.begin(), robot.end()));
  const std::string prof = game::to_json(p);
  write_file(o.examples + "/xl330.json", std::vector<u8>(prof.begin(), prof.end()));
  std::printf("wrote servo_steps.csv, servo_chirp.csv, robot.csv and xl330.json to %s\n", o.examples.c_str());
  return 0;
}

/// --demo-spur [--netz play.onnx] [--seed SECONDS]: the Studio's Micro Duck example level, played
/// as the Studio plays it (60 Hz frames); once a second what the duck does.
int demo_trace(const Options& o) {
  // Kern's networks as the Studio loads them: kern/policies/ (or --netz for the play network).
  std::string dir = __FILE__;
  dir = dir.substr(0, dir.find_last_of('/')) + "/../policies/";
  for (const char* file : {"jump.onnx", "play.onnx"}) {
    const std::string path = std::string(file) == "play.onnx" && !o.play_net.empty() ? o.play_net : dir + file;
    auto p = std::make_shared<game::WalkerPolicy>();
    std::string err;
    const std::vector<u8> bytes = read_file(path);
    if (bytes.empty() || !game::parse_onnx_policy(Span<const u8>(bytes.data(), bytes.size()), *p, &err)) { std::fprintf(stderr, "%s: %s\n", path.c_str(), err.c_str()); return 1; }
    p->file = file;
    game::register_walker_policy(p);
  }
  Renderer renderer;
  renderer.set_headless();
  game::GameWorld w(renderer);
  game::Level l = game::micro_duck_level();
  w.sync(l);
  if (!w.start(l, game::SimMode::play)) return 1;
  const game::ActorId duck = l.world.player;
  const i32 secs = o.seed > 1 ? static_cast<i32>(o.seed) : 120;  // --seed: how many seconds
  for (i32 i = 0; i < 60 * secs; ++i) {
    game::PlayInput in;
    if (std::getenv("KERN_JUMP_AT") && i / 60 == std::atoi(std::getenv("KERN_JUMP_AT")) && i % 60 < 3) in.robot = 256;  // key 7
    w.step(1.0f / 60, in);
    if (i % 60) continue;
    Mat4 m;
    w.actor_matrix(duck, m);
    f32 ob[game::GameWorld::kPlayObs] = {};
    w.walker_play_observation(duck, ob);
    f32 a[game::GameWorld::kPlayActions] = {};
    if (const auto net = game::walker_policy("play.onnx")) net->run(ob, a);
    std::printf("t %3d pos %+.2f %+.2f %-10s %-12s ball %d (%+.2f %+.2f) sock %d (%+.2f %+.2f) hold %d still %.1f walk %+.1f | net fwd %+.2f turn %+.2f kick %+.2f pick %+.2f\n", i / 60,
                m.translation().x, m.translation().y, w.walker_state(duck).c_str(), w.walker_driving(duck).c_str(), static_cast<int>(ob[0]), ob[1], ob[2],
                static_cast<int>(ob[4]), ob[5], ob[6], static_cast<int>(ob[10]), ob[21], ob[22], a[0], a[2], a[6], a[7]);
  }
  return 0;
}

}  // namespace

/// Pollen's moves beyond velstand (pick, kicks, sit ...): the robot's own ONNX files, from the
/// repository (third_party/microduck) or --policies DIR.
void load_pollen_policies(const std::string& dir_in) {
  std::string dir = dir_in;
  if (dir.empty()) {
    dir = __FILE__;
    dir = dir.substr(0, dir.find_last_of('/')) + "/../third_party/microduck/";
  }
  if (!dir.empty() && dir.back() != '/') dir += '/';
  json::Value m;
  if (!json::parse(game::micro_duck_manifest(), m)) return;
  for (const json::Value& p : m["policies"].items()) {
    const std::string file = p["file"].as_string();
    if (game::walker_policy(file)) continue;
    const std::vector<u8> bytes = read_file(dir + file);
    auto pol = std::make_shared<game::WalkerPolicy>();
    if (bytes.empty() || !game::parse_onnx_policy(Span<const u8>(bytes.data(), bytes.size()), *pol)) continue;
    pol->file = file;
    game::register_walker_policy(pol);
  }
}

int main(int argc, char** argv) {
  physics::set_length_units(game::kWalkerLengthUnits);  // Box3D's tolerances in the robot's real size (walker.h)
  for (int i = 1; i < argc; ++i) if (std::strcmp(argv[i], "--progress-json") == 0) {
    std::signal(SIGTERM, request_stop); std::signal(SIGINT, request_stop); break;
  }
  if (argc == 2 && std::strcmp(argv[1], "--hip-check") == 0) {
#ifdef KERN_LEHRER_HIP
    if (!hip_lehrer_check()) return 1;
    std::printf("HIP devices: %d\n", hip_lehrer_devices());
    return 0;
#else
    std::fprintf(stderr, "Lehrer built without HIP\n"); return 2;
#endif
  }
  Options o;
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    auto next = [&]() -> const char* { return i + 1 < argc ? argv[++i] : ""; };
    if (a == "--progress-json") o.progress_json = true;
    else if (a == "--full-checkpoint") o.full_checkpoint = true;
    else if (a == "--task") o.task = next();
    else if (a == "--scenario") o.scenario = next();
    else if (a == "--envs") o.envs = std::atoi(next());
    else if (a == "--threads") o.threads = std::atoi(next());
    else if (a == "--iterations") o.iterations = std::atoi(next());
    else if (a == "--steps") o.steps = std::atoi(next());
    else if (a == "--seed") o.seed = static_cast<u64>(std::atoll(next()));
    else if (a == "--out") o.out = next();
    else if (a == "--eval") o.eval = next();
    else if (a == "--nullpunkte-studie") o.zero_study = true;
    else if (a == "--enden-studie") o.end_study = true;
    else if (a == "--teile") o.parts_off_deg = static_cast<f32>(std::atof(next()));
    else if (a == "--nullpunkte-tabelle") o.zero_table = true;
    else if (a == "--fehler") o.zero_error_deg = static_cast<f32>(std::atof(next()));
    else if (a == "--echt-profil") o.real_profile = next();
    else if (a == "--als-lehrer") o.as_teacher = true;
    else if (a == "--episodes") o.episodes = std::atoi(next());
    else if (a == "--log") o.log = next();
    else if (a == "--save-every") o.save_every = std::atoi(next());
    else if (a == "--init-std") o.init_std = static_cast<f32>(std::atof(next()));
    else if (a == "--lr") o.learning_rate = static_cast<f32>(std::atof(next()));
    else if (a == "--entropy") o.entropy = static_cast<f32>(std::atof(next()));
    else if (a == "--substeps") o.substeps = std::atoi(next());
    else if (a == "--critic") o.critic = parse_dims(next());
    else if (a == "--actor") o.actor = parse_dims(next());
    else if (a == "--epochs") o.epochs = std::atoi(next());
    else if (a == "--minibatches") o.minibatches = std::atoi(next());
    else if (a == "--adaptive-lr") o.adaptive = std::atoi(next());
    else if (a == "--kl") o.kl = static_cast<f32>(std::atof(next()));
    else if (a == "--warm-start") o.warm = next();
    else if (a == "--checkpoint") o.checkpoint = next();
    else if (a == "--resume") o.resume = next();
    else if (a == "--weiter-von") o.from = next();
    else if (a == "--warmstart-von") o.warm_from = next();
    else if (a == "--lehrer-stand") o.stand_teacher = next();
    else if (a == "--lehrer-lauf") o.walk_teacher = next();
    else if (a == "--eval-every") o.eval_every = std::atoi(next());
    else if (a == "--stop-after-jump") o.stop_after_jump = 1;
    else if (a == "--fingerprint") o.fingerprint = std::atoi(next());
    else if (a == "--kennung") o.kennung = true;
    else if (a == "--trace") o.trace = next();
    else if (a == "--kommando") o.command = next();
    else if (a == "--start") o.start = next();
    else if (a == "--befehle") o.own_commands = true;
    else if (a == "--runde") o.round = std::atoi(next());
    else if (a == "--zustand") o.state = next();
    else if (a == "--gelenke") o.joints = true;
    else if (a == "--kollisionen") o.collisions = true;
    else if (a == "--kalibrieren") o.calibrate = next();
    else if (a == "--servo-aus-fit") o.fit = next();
    else if (a == "--name") o.fit_name = next();
    else if (a == "--quelle") o.fit_source = next();
    else if (a == "--pruefen") o.holdout = next();
    else if (a == "--profil") o.profile = next();
    else if (a == "--masse") o.robot_mass = static_cast<f32>(std::atof(next()));
    else if (a == "--abgleich") o.compare = next();
    else if (a == "--referenz") o.referenz = next();
    else if (a == "--kontakte") {
      const std::string k = next();
      if (k != "warp" && k != "mujoco") { std::fprintf(stderr, "--kontakte: warp or mujoco\n"); return 2; }
      kontakte = k;
    }
    else if (a == "--pruefstand") o.pruefstand = next();
    else if (a == "--messfahrt-pruefen") o.drives = next();
    else if (a == "--beispiele") o.examples = next();
    else if (a == "--vorbild") o.demo = next();
    else if (a == "--vorbild-suchen") o.demo_search = next();
    else if (a == "--vorbild-pruefen") o.demo_check = next();
    else if (a == "--nachahmen") o.rounds = std::atoi(next());
    else if (a == "--episoden") o.round_episodes = std::atoi(next());
    else if (a == "--uebungs-std") o.practice_std = static_cast<f32>(std::atof(next()));
    else if (a == "--keep-every") o.keep_every = std::atoi(next());
    else if (a == "--randomized") o.randomized = 1;
    else if (a == "--spielen-pruefen") o.play_eval = next();
    else if (a == "--spielen-ueben") o.play_practice = next();
    else if (a == "--spielen") o.play = 1;
    else if (a == "--policies") o.policies = next();
    else if (a == "--laufnetz") o.walking = next();
    else if (a == "--aktionen") o.replay = next();
    else if (a == "--spielen-spur") o.play = 2;
    else if (a == "--netz") o.play_net = next();
    else if (a == "--biss-fenster") o.play = 3;
    else if (a == "--halt-messen") o.play = 4;
    else if (a == "--huelle-messen") o.play = 5;
    else if (a == "--demo-spur") o.play = 6;
    else if (a == "--nachahmungs-lohn") o.imitate_reward = static_cast<f32>(std::atof(next()));
    else {
      std::fprintf(stderr,
                   "usage: kern_lehrer [--task jump|stand|velocity|standup|velstand] [--scenario file.json] [--envs N] [--threads N] [--iterations 600] [--steps 24] [--seed 1]\n"
                   "                  [--out task.onnx] [--log log.csv] [--checkpoint run.ckpt] [--resume run.ckpt] [--save-every 25]\n"
                   "                  [--warm-start velstand|none] [--init-std 0.3] [--lr 1e-3] [--entropy 0.005]\n"
                   "                  [--weiter-von other.ckpt]   another training's learner goes on here, on this robot (a changed weight, battery, randomisation)\n"
                   "                  [--warmstart-von walk.ckpt|walk.onnx]   another task's learner as the start, counted from 0 (velstand begins as the walk)\n"
                   "                  [--lehrer-stand standup.onnx --lehrer-lauf walking.onnx]   the two teachers velstand imitates (fallen frames, upright frames)\n"
                   "                  [--critic 256,128] [--actor 512,256,128] [--epochs 5] [--minibatches 4] [--adaptive-lr 1] [--kl 0.01]\n"
                   "                  [--substeps 16] [--eval-every 10] [--stop-after-jump] [--profil servo.json|xl330|hd1910|hd1910-b] [--masse kg]\n"
                   "       kern_lehrer --fingerprint 400       one state hash per control tick (determinism)\n"
                   "       kern_lehrer --kennung [--threads N]  the text the trainer's id is made of (kern/tools/trainer_id.sh)\n"
                   "       kern_lehrer --eval policy.onnx [--episodes 10]                 how a jump policy jumps\n"
                   "       kern_lehrer --eval policy.onnx --task velocity [--profil hd1910] [--masse kg]   does a walking network walk (stand, forward, turn), on this robot\n"
                   "       kern_lehrer --servo-aus-fit bam_fit.json --name hd1910-mine [--quelle text] [--out servo.json]   BAM's fit of one's own servos (bam.fit --actuator sts3215 --model m6) as a servo profile: --profil servo.json trains and checks on it\n"
                   "       kern_lehrer --eval policy.onnx --task standup [--profil hd1910] [--masse kg]   does a stand-up network get up (from its front, its back, sitting, standing, its side)\n"
                   "       kern_lehrer --eval standup.onnx --task velstand --als-lehrer [--profil hd1910]   does it get up as velstand's stand teacher, seeing what the distillation shows it\n"
                   "       kern_lehrer --trace policy.onnx --task standup --start front|back|sitting|standing|side [--befehle] [--runde N] [--zustand out.json]   a stand-up from one start; --befehle: the recipe's own commands, not the plain stand; --runde: the curricula as at iteration N; --zustand: every tick's state and terms (tools/referenz/aufstehen_soll.py)\n"
                   "       kern_lehrer --trace policy.onnx [--task jump] [--kommando vx,vy,wz] [--kontakte mujoco] [--profil hd1910] [--masse kg] [--gelenke]   one clean episode tick by tick (height, contacts, reward terms; --gelenke: the joints too)\n"
                   "       kern_lehrer --kollisionen [--task velocity]   what the task's duck can collide (JSON), for tools/referenz/kollisionen.py\n"
                   "       kern_lehrer --kalibrieren bench1.csv,bench2.csv [--pruefen held.csv] [--profil start.json] [--out servo.json]\n"
                   "       kern_lehrer --abgleich robot.csv [--profil servo.json]   how far the simulation is from a robot log\n"
                   "       kern_lehrer --referenz ist.json [--policies dir] [--laufnetz net.onnx] [--pruefstand a.csv,b.csv] [--kontakte mujoco|warp] [--aktionen soll.json]   the Micro Duck as Kern simulates it (with --aktionen: the reference's actions open loop), for tools/referenz (docs/referenzvergleich.md); contact points as CPU MuJoCo picks them (the SOLL), or as MuJoCo Warp\n"
                   "       kern_lehrer --messfahrt-pruefen DIR|a.json,b.json [--profil hd1910]   drives of kern_robotd --messfahrt (BAM's logs) against the servo's model: is this servo the one Kern trains for?\n"
                   "       kern_lehrer --beispiele DIR    example bench and robot logs (made in the simulation) in the formats above\n"
                   "       training with --profil servo.json (or a servo Kern knows: xl330, hd1910, hd1910-b) builds the ducks with that servo profile;\n"
                   "       --masse 0.812: the built robot's weight, weighed (kg) - until then training draws it from what the profile says it may weigh\n"
                   "       kern_lehrer --vorbild-suchen demo.json [--iterations 120]   search the jump's demonstration (CMA-ES)\n"
                   "       kern_lehrer --vorbild-pruefen builtin|demo.json             how the demonstration jumps\n"
                   "       training with --vorbild builtin|demo.json [--nachahmen 5] [--episoden 64] [--uebungs-std 0.2]: imitate first, then practise\n"
                   "       kern_lehrer --spielen [--nachahmen 12] [--episoden 32] [--out play.onnx]   the play network (ball, sock): imitation\n"
                   "       kern_lehrer --spielen-pruefen vorbild|play.onnx [--episodes 24]   how the demonstration or a network plays\n"
                   "       kern_lehrer --spielen-ueben play.onnx [--iterations 300] [--envs 32] [--out play_geuebt.onnx]   then practise (PPO, the rewards only)\n"
                   "       kern_lehrer --spielen-spur [--seed N] [--randomized] [--netz play.onnx]   one play episode, decision by decision\n"
                   "       kern_lehrer --biss-fenster | --halt-messen   where the beak gets a sock / how far the duck goes after stop\n"
                   "       kern_lehrer --huelle-messen                  what the walking network does on the play layer's commands\n");
      return 2;
    }
  }
  if (!o.scenario.empty()) {
    const std::vector<u8> bytes = read_file(o.scenario);
    if (bytes.empty() || bytes.size() > 16384) {
      std::fprintf(stderr, "invalid or oversized scenario file: %s\n", o.scenario.c_str());
      return 2;
    }
    o.task = "scenario:" + std::string(bytes.begin(), bytes.end());
    if (!make_task(o.task)) {
      std::fprintf(stderr, "invalid scenario JSON: %s\n", o.scenario.c_str());
      return 2;
    }
  }
  if (!o.walking.empty()) {
    // In place of the built-in velstand: registered under its name before anything asks for it.
    const std::vector<u8> bytes = read_file(o.walking);
    auto pol = std::make_shared<game::WalkerPolicy>();
    std::string err;
    if (bytes.empty() || !game::parse_onnx_policy(Span<const u8>(bytes.data(), bytes.size()), *pol, &err) || pol->dims.empty() || pol->dims.front() != 61 || pol->dims.back() != 14) {
      std::fprintf(stderr, "cannot use %s as the walking network: %s\n", o.walking.c_str(), err.c_str());
      return 1;
    }
    pol->file = "velstand.onnx";
    game::register_walker_policy(pol);
    std::fprintf(stderr, "walking network: %s (in place of velstand)\n", o.walking.c_str());
  }
  load_pollen_policies(o.policies);
  if (o.kennung) {
    // (the id is the build's own: no network or policy from outside)
    if (!o.walking.empty() || !o.policies.empty()) { std::fprintf(stderr, "--kennung takes no --laufnetz and no --policies\n"); return 2; }
    return print_kennung(o.threads);
  }
  if (o.fingerprint > 0) {  // the determinism fingerprint (docs/lehrer.md): one hash per control tick
    const std::vector<u64> h = determinism_fingerprint(o.fingerprint);
    for (std::size_t i = 0; i < h.size(); ++i) std::printf("%zu %016llx\n", i, static_cast<unsigned long long>(h[i]));
    return 0;
  }
  if (!make_task(o.task)) { std::fprintf(stderr, "unknown task %s\n", o.task.c_str()); return 2; }
  if (o.collisions) return print_collisions(o);
  if (o.zero_table) return zero_table(o);
  if (o.zero_study) return zero_study(o);
  if (o.end_study) return end_study(o);
  if (!o.eval.empty()) return evaluate(o);
  if (!o.trace.empty()) return trace(o);
  if (!o.fit.empty()) return servo_from_fit(o);
  if (!o.calibrate.empty()) return calibrate(o);
  if (!o.drives.empty()) return judge_drives(o);
  if (!o.compare.empty()) return compare(o);
  if (!o.referenz.empty()) return referenz(o);
  if (!o.examples.empty()) return examples(o);
  if (!o.demo_search.empty()) return demo_search(o);
  if (!o.demo_check.empty()) return demo_check(o);
  if (!o.play_eval.empty()) return play_check(o);
  if (!o.play_practice.empty()) return play_practice(o);
  if (o.play == 2) return play_trace(o);
  if (o.play == 3) { measure_bite(kPlayBeakOpen, kPlayBeakClose, true, thread_pool(max_of(1, static_cast<i32>(std::thread::hardware_concurrency())))); return 0; }
  if (o.play == 4) { measure_stop(); return 0; }
  if (o.play == 5) { measure_envelope(); return 0; }
  if (o.play == 6) return demo_trace(o);
  if (o.play) return play_train(o);
  if (o.out.empty()) o.out = o.scenario.empty() ? o.task + ".onnx" : "scenario.onnx";
  // The training itself (lehrer_train.cpp: everything of it counts into the trainer's id).
  return train(o, stop_requested);
}
