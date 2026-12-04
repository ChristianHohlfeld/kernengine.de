// kern_lehrer: trains a Micro Duck policy headless on all cores (docs/lehrer.md).
//
//   kern/tools/lehrer.sh                      builds kern/build/kern_lehrer (native, optimised)
//   kern_lehrer --task jump --iterations 600 --out jump.onnx
//   kern_lehrer --eval jump.onnx               the jump on the clean robot in the Studio's physics
//
// Long runs (on a server, say): --checkpoint run.ckpt saves the whole learner every --save-every
// iterations; --resume run.ckpt carries on from it.
#include <atomic>
#include <chrono>
#include <csignal>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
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
#include "kern/lehrer/kalibrierung.h"
#include "kern/lehrer/onnx_export.h"
#include "kern/lehrer/ppo.h"
#include "kern/lehrer/recipe.h"
#include "kern/lehrer/vorbild.h"
#include "kern/lehrer/spielen.h"
#include "kern/core/json.h"
#include "kern/game/demos.h"
#include "kern/gfx/renderer.h"

using namespace kern;
using namespace kern::lehrer;

namespace {
static_assert(std::atomic<bool>::is_always_lock_free);
std::atomic<bool> stop_requested{false};
void request_stop(int) { stop_requested.store(true, std::memory_order_relaxed); }

struct Options {
  std::string task = "jump", scenario, out, eval, log, checkpoint, resume, warm, trace;
  std::string referenz, pruefstand;
  std::string calibrate, holdout, profile, compare, examples, demo, demo_search, demo_check, play_eval;
  i32 play = 0;
  bool progress_json = false, full_checkpoint = false;
  std::string policies;
  std::string walking;  // --laufnetz: this network walks in place of velstand (the other direction: a network trained in Kern)
  i32 rounds = 0, round_episodes = 0, keep_every = 0, randomized = 0;
  std::string play_net, play_practice;
  f32 practice_std = 0, imitate_reward = -1;
  i32 envs = 0, threads = 0, iterations = 600, steps = 0, save_every = 25, episodes = 10;
  i32 substeps = 0, eval_every = 10, stop_after_jump = 0, fingerprint = 0;
  f32 init_std = 0, learning_rate = 0, entropy = -1;  // 0 / -1: the recipe's
  std::vector<i32> critic, actor;
  i32 epochs = 0, minibatches = 0, adaptive = -1;
  f32 kl = 0;
  u64 seed = 1;
};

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

void act_onnx(void* user, const f32* o, f32* a) { static_cast<const game::WalkerPolicy*>(user)->run(o, a); }
void act_ppo(void* user, const f32* o, f32* a) { static_cast<const Ppo*>(user)->act(o, a); }

void print_report(const char* what, const JumpReport& r) {
  std::printf("%s: %d of %d episodes a real jump, trunk in the air %.1f mm above standing (best %.1f), rose %.1f mm, flight %.3f s (best %.3f), "
              "tilt %.0f deg, fell %d\n", what, r.jumps, r.episodes, r.height_mm, r.best_height_mm, r.rise_mm, r.flight_s, r.best_flight_s, r.tilt_deg, r.falls);
}

bool load_demo(const std::string& name, JumpDemo& d);

/// One clean episode of `policy`, tick by tick: the trunk's height, contacts and every reward term.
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
  DuckEnv env(make_task(o.task), 1000 + o.seed, game::kWalkerSubsteps);
  env.task().randomize = o.randomized != 0;
  if (o.randomized) env.task().progress(100000);
  env.reset();
  const f32 z0 = env.probe().position.z;
  for (;;) {
    f32 a[kActions];
    if (teacher) teacher->act(env.observation(), env.probe(), env.steps(), a);
    else p.run(env.observation(), a);
    const Env::Step s = env.step(a);
    const auto& q = env.probe();
    std::printf("%4d  z %+6.1f mm  feet %d%d body %d  up %.2f  tilt x %+.2f y %+.2f |", env.steps(), (q.position.z - z0) * 1000, q.foot_contact[0], q.foot_contact[1],
                q.body_contact, -q.gravity.z, q.gravity.x, q.gravity.y);
    for (const auto& [name, v] : env.task().terms)
      if (v != 0) std::printf(" %s %.3f", name, v);
    std::printf("\n");
    if (s.terminal || s.timeout) break;
  }
  std::printf("return %.3f\n", env.episode_return());
  return 0;
}

int evaluate(const Options& o) {
  game::WalkerPolicy p;
  std::string err;
  const std::vector<u8> bytes = read_file(o.eval);
  if (bytes.empty() || !game::parse_onnx_policy(Span<const u8>(bytes.data(), bytes.size()), p, &err)) {
    std::fprintf(stderr, "cannot read %s: %s\n", o.eval.c_str(), err.c_str());
    return 1;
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

bool load_profile(const Options& o, game::ServoProfile& p) {
  p = game::xl330_profile();
  if (o.profile.empty()) return true;
  const std::vector<u8> bytes = read_file(o.profile);
  std::string err;
  if (bytes.empty() || !game::servo_profile_from_json(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()), p, &err)) {
    std::fprintf(stderr, "cannot read the profile %s: %s\n", o.profile.c_str(), err.c_str());
    return false;
  }
  return true;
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

void print_profile(const game::ServoProfile& p) {
  std::printf("  K %.4f N*m/rad  D %.5f N*m*s/rad  F %.5f N*m  T %.4f N*m  armature %.6f kg*m^2  delay %.1f ms\n", p.stiffness, p.damping, p.friction,
              p.torque, p.armature, p.delay * 1000);
}

int calibrate(const Options& o) {
  game::ServoProfile start;
  if (!load_profile(o, start)) return 1;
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
  if (!load_profile(o, servo)) return 1;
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
    level.find(duck)->controller->autonomous = false;
    level.world.player = 0;
  }
  ~ReferenzWorld() { world.reset(); }
  bool start() { return world->start(level, game::SimMode::simulate); }
};

int referenz(const Options& o) {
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
  struct Lauf { const char* name; f32 vx, vy, wz, seconds; bool rollers = false; const char* skill = nullptr; f32 skill_at = 0; bool play = false; };
  // How far a run's numbers move by themselves (tools/referenz/pollen_soll.py STREUUNG): the standing
  // robot started a little higher, 8 times, in steps of 0.1 mm.
  constexpr int kScatterRuns = 8;
  constexpr f32 kScatterStep = 1e-4f;
  // ("home": no policy - the servos hold the home pose, the robot stands on its motors alone)
  const Lauf laeufe[] = {{"home", 0, 0, 0, 4}, {"stehen", 0, 0, 0, 8}, {"vor_0.2", 0.2f, 0, 0, 10}, {"vor_0.4", 0.4f, 0, 0, 10}, {"drehen_1.0", 0, 0, 1.0f, 8},
                         // (on its roller skates, roller.onnx at the manifest's action scale: only with --policies)
                         {"rollen_0.4", 0.4f, 0, 0, 8, true},
                         // (one of its one-shot moves: it stands a second, then picks from the ground - alpha_ground_pick.onnx)
                         {"aufheben", 0, 0, 0, 6, false, "pick", 1.0f},
                         // (with gear play at every servo, as the policies are trained: Pollen's scene_backlash.xml)
                         {"home_spiel", 0, 0, 0, 4, false, nullptr, 0, true}, {"stehen_spiel", 0, 0, 0, 8, false, nullptr, 0, true},
                         {"vor_0.4_spiel", 0.4f, 0, 0, 10, false, nullptr, 0, true}, {"drehen_1.0_spiel", 0, 0, 1.0f, 8, false, nullptr, 0, true},
                         // (the pick with gear play, as that policy is trained: how low the beak gets on the robot as it is)
                         {"aufheben_spiel", 0, 0, 0, 6, false, "pick", 1.0f, true},
                         // (backwards, as the autonomy steps back from a ball it lost sight of)
                         {"rueck_0.2", -0.2f, 0, 0, 8}, {"rueck_0.2_spiel", -0.2f, 0, 0, 8, false, nullptr, 0, true}};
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
    if (home) {
      w.set_walker_external(r.duck, true);
      w.set_walker_action(r.duck, zero);
    }
    // The policy is fed as the script feeds it: the command at once, the joint speeds of this tick.
    w.set_walker_script_timing(r.duck, true);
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
    // (and backwards at 0.2 m/s: Pollen's policy does not walk on that command, the robot stands there too -
    // tools/referenz/pollen_soll.py STREUUNG)
    if (std::strcmp(l.name, "stehen") != 0 && std::strcmp(l.name, "stehen_spiel") != 0 && std::strcmp(l.name, "rueck_0.2") != 0 && std::strcmp(l.name, "rueck_0.2_spiel") != 0) continue;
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
  for (int push = 0; push < 2; ++push) {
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
    if (!world.start(level, game::SimMode::simulate)) { std::fprintf(stderr, "the sole bench does not start\n"); std::fclose(f); return 1; }
    const physics::Body body = world.actor_body(id);
    const f32 sub_step = 1.0f / (game::kWalkerStepHz * static_cast<f32>(game::kWalkerSubsteps));
    const f32 dt = 1.0f / (game::kWalkerStepHz * std::sqrt(S));  // one step, real seconds
    std::fprintf(f, ",\n\"%s\":{\"masse\":%.9g,\"traegheit\":%.9g,\"ruhe\":%.9g,\"rampe\":%.9g,\"ticks\":[", push ? "sohle_schieben" : "sohle",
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
    game::ServoProfile servo = game::xl330_profile();
    servo.delay = 0;  // (the bench is the motor alone: the reference's commands arrive as they are logged)
    std::fprintf(f, ",\n\"pruefstand\":[");
    for (std::size_t i = 0; i < logs.size(); ++i) {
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
    write_file(out, export_onnx(learner->actor(), learner->actor_normalizer(), play_metadata()));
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
    else if (a == "--eval-every") o.eval_every = std::atoi(next());
    else if (a == "--stop-after-jump") o.stop_after_jump = 1;
    else if (a == "--fingerprint") o.fingerprint = std::atoi(next());
    else if (a == "--trace") o.trace = next();
    else if (a == "--kalibrieren") o.calibrate = next();
    else if (a == "--pruefen") o.holdout = next();
    else if (a == "--profil") o.profile = next();
    else if (a == "--abgleich") o.compare = next();
    else if (a == "--referenz") o.referenz = next();
    else if (a == "--pruefstand") o.pruefstand = next();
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
    else if (a == "--spielen-spur") o.play = 2;
    else if (a == "--netz") o.play_net = next();
    else if (a == "--biss-fenster") o.play = 3;
    else if (a == "--halt-messen") o.play = 4;
    else if (a == "--demo-spur") o.play = 6;
    else if (a == "--nachahmungs-lohn") o.imitate_reward = static_cast<f32>(std::atof(next()));
    else {
      std::fprintf(stderr,
                   "usage: kern_lehrer [--task jump|stand] [--scenario file.json] [--envs N] [--threads N] [--iterations 600] [--steps 24] [--seed 1]\n"
                   "                  [--out task.onnx] [--log log.csv] [--checkpoint run.ckpt] [--resume run.ckpt] [--save-every 25]\n"
                   "                  [--warm-start velstand|none] [--init-std 0.3] [--lr 1e-3] [--entropy 0.005]\n"
                   "                  [--critic 256,128] [--actor 512,256,128] [--epochs 5] [--minibatches 4] [--adaptive-lr 1] [--kl 0.01]\n"
                   "                  [--substeps 16] [--eval-every 10] [--stop-after-jump] [--profil servo.json]\n"
                   "       kern_lehrer --fingerprint 400       one state hash per control tick (determinism)\n"
                   "       kern_lehrer --eval policy.onnx [--episodes 10]\n"
                   "       kern_lehrer --trace policy.onnx [--task jump]   one clean episode tick by tick (height, contacts, reward terms)\n"
                   "       kern_lehrer --kalibrieren bench1.csv,bench2.csv [--pruefen held.csv] [--profil start.json] [--out servo.json]\n"
                   "       kern_lehrer --abgleich robot.csv [--profil servo.json]   how far the simulation is from a robot log\n"
                   "       kern_lehrer --referenz ist.json [--policies dir] [--laufnetz net.onnx] [--pruefstand a.csv,b.csv]   the Micro Duck as Kern simulates it, for tools/referenz (docs/referenzvergleich.md)\n"
                   "       kern_lehrer --beispiele DIR    example bench and robot logs (made in the simulation) in the formats above\n"
                   "       training with --profil servo.json builds the ducks with that servo profile\n"
                   "       kern_lehrer --vorbild-suchen demo.json [--iterations 120]   search the jump's demonstration (CMA-ES)\n"
                   "       kern_lehrer --vorbild-pruefen builtin|demo.json             how the demonstration jumps\n"
                   "       training with --vorbild builtin|demo.json [--nachahmen 5] [--episoden 64] [--uebungs-std 0.2]: imitate first, then practise\n"
                   "       kern_lehrer --spielen [--nachahmen 12] [--episoden 32] [--out play.onnx]   the play network (ball, sock): imitation\n"
                   "       kern_lehrer --spielen-pruefen vorbild|play.onnx [--episodes 24]   how the demonstration or a network plays\n"
                   "       kern_lehrer --spielen-ueben play.onnx [--iterations 300] [--envs 32] [--out play_geuebt.onnx]   then practise (PPO, the rewards only)\n"
                   "       kern_lehrer --spielen-spur [--seed N] [--randomized] [--netz play.onnx]   one play episode, decision by decision\n"
                   "       kern_lehrer --biss-fenster | --halt-messen   where the beak gets a sock / how far the duck goes after stop\n");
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
  if (o.fingerprint > 0) {  // the determinism fingerprint (docs/lehrer.md): one hash per control tick
    const std::vector<u64> h = determinism_fingerprint(o.fingerprint);
    for (std::size_t i = 0; i < h.size(); ++i) std::printf("%zu %016llx\n", i, static_cast<unsigned long long>(h[i]));
    return 0;
  }
  if (!make_task(o.task)) { std::fprintf(stderr, "unknown task %s\n", o.task.c_str()); return 2; }
  if (!o.eval.empty()) return evaluate(o);
  if (!o.trace.empty()) return trace(o);
  if (!o.calibrate.empty()) return calibrate(o);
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
  if (o.play == 6) return demo_trace(o);
  if (o.play) return play_train(o);
  if (o.out.empty()) o.out = o.scenario.empty() ? o.task + ".onnx" : "scenario.onnx";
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
  if (!load_profile(o, recipe.servo)) return 1;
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
  const i32 per_worker = max_of(1, o.envs / threads);
  o.envs = per_worker * threads;
  ThreadBackend backend(
      threads, per_worker, o.seed,
      [&](i32 first, i32 count, u64 seed) {
        std::vector<std::unique_ptr<Env>> v;
        for (i32 i = 0; i < count; ++i) {
          auto env = make_env(recipe, seed, first + i);
          if(o.full_checkpoint)env->enable_checkpoint();
          v.push_back(std::move(env));
        }
        return v;
      },
      [&](Env& e, i32 it) { prepare_env(static_cast<DuckEnv&>(e), recipe, it); });
  std::unique_ptr<Ppo> learner = make_learner(recipe, o.seed);
  if (!learner) { std::fprintf(stderr, "cannot warm-start from %s\n", recipe.warm_start.c_str()); return 1; }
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
    w.vector(export_onnx(ppo.actor(),ppo.actor_normalizer(),micro_duck_metadata(o.task)));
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
        p.size()>=8&&std::memcmp(p.data(),"KERNPPO2",8)==0&&ppo.load(p.data(),p.size())&&
        ppo.iteration()==iteration&&backend.load(c.data(),c.size())&&(imitation?imitation->load(i.data(),i.size()):i.empty());
      if(loaded)checkpoint_progress.assign(progress.begin(),progress.end());
    }else loaded=!bytes.empty()&&ppo.load(bytes.data(),bytes.size());
    if(!loaded||ppo.iteration()>o.iterations){std::fprintf(stderr,"cannot resume from %s\n",o.resume.c_str());return 1;}
    std::printf("resumed at iteration %d (%lld steps)\n", ppo.iteration(), static_cast<long long>(ppo.total_steps()));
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
    if(!write_file(o.out,export_onnx(ppo.actor(),ppo.actor_normalizer(),micro_duck_metadata(o.task))))return 1;
  }
  if (!o.full_checkpoint && recipe.imitate && o.resume.empty()) {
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
    write_file(stem + "_nachgeahmt.onnx", export_onnx(ppo.actor(), ppo.actor_normalizer(), micro_duck_metadata(o.task)));
    if (!o.checkpoint.empty()) write_file(o.checkpoint + ".nachgeahmt", ppo.save());
  }
  FILE* log = o.log.empty() ? nullptr : std::fopen(o.log.c_str(), o.resume.empty() ? "w" : "a");
  if (log && o.resume.empty())
    std::fprintf(log, "iteration,steps,seconds,mean_reward,mean_return,mean_length,episodes,value_loss,entropy,mean_std,learning_rate,steps_per_second,jumps,height_mm,flight_s,falls\n");
  std::printf("training %s: %d envs on %d threads, %d steps each per iteration, physics %d sub-steps, warm start %s\n", o.task.c_str(), o.envs,
              threads, recipe.ppo.steps_per_env, recipe.substeps, o.resume.empty() ? recipe.warm_start.c_str() : "(resumed)");
  const auto start = std::chrono::steady_clock::now();
  bool jumped = false;
  for (i32 it = ppo.iteration() + 1; it <= o.iterations && !stop_requested; ++it) {
    before_learning(ppo, recipe);
    const IterationStats s = train_iteration(ppo, backend);
    const f64 seconds = std::chrono::duration<f64>(std::chrono::steady_clock::now() - start).count();
    const f64 sps = static_cast<f64>(o.envs) * recipe.ppo.steps_per_env / (s.collect_seconds + s.learn_seconds);
    JumpReport rep;
    const bool evaluated = o.task == "jump" && o.eval_every > 0 && it % o.eval_every == 0;
    if (evaluated) rep = evaluate_jump(act_ppo, &ppo, 5, 1000, game::kWalkerSubsteps);
    std::printf("it %5d  %8.0f s  return %7.3f  len %5.1f  value %7.4f  std %.3f  lr %.1e  %5.0f steps/s (collect %.2fs, learn %.2fs)", s.iteration, seconds,
                s.mean_return, s.mean_length, s.value_loss, s.mean_std, s.learning_rate, sps, s.collect_seconds, s.learn_seconds);
    if (evaluated) std::printf("  | jumps %d/5 up %.1f mm rise %.1f mm flight %.2f s tilt %.0f falls %d", rep.jumps, rep.height_mm, rep.rise_mm, rep.flight_s, rep.tilt_deg, rep.falls);
    std::printf("\n");
    if (evaluated && rep.jumps >= 4 && !jumped) {
      jumped = true;
      std::printf("FIRST REAL JUMP at iteration %d: %lld steps, %.0f s (%d threads)\n", s.iteration, static_cast<long long>(s.steps), seconds, threads);
      write_file(o.out, export_onnx(ppo.actor(), ppo.actor_normalizer(), micro_duck_metadata(o.task)));
    }
    std::fflush(stdout);
    if (log) {
      std::fprintf(log, "%d,%lld,%.1f,%g,%g,%g,%d,%g,%g,%g,%g,%.0f,%d,%.1f,%.3f,%d\n", s.iteration, static_cast<long long>(s.steps), seconds, s.mean_reward,
                   s.mean_return, s.mean_length, s.episodes, s.value_loss, s.entropy, s.mean_std, s.learning_rate, sps, evaluated ? rep.jumps : -1,
                   rep.height_mm, rep.flight_s, rep.falls);
      std::fflush(log);
    }
    if (o.keep_every > 0 && it % o.keep_every == 0) {  // snapshots to choose from afterwards
      char name[64];
      std::snprintf(name, sizeof name, "_it%05d.onnx", it);
      const std::string stem = o.out.size() > 5 && o.out.substr(o.out.size() - 5) == ".onnx" ? o.out.substr(0, o.out.size() - 5) : o.out;
      write_file(stem + name, export_onnx(ppo.actor(), ppo.actor_normalizer(), micro_duck_metadata(o.task)));
    }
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
      if ((!jumped || !o.stop_after_jump) && !write_file(o.out, export_onnx(ppo.actor(), ppo.actor_normalizer(), micro_duck_metadata(o.task)))) {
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
    if(o.progress_json){
      std::printf("KERN_PROGRESS %s\n",checkpoint_progress.c_str());std::fflush(stdout);
    }
    if (jumped && o.stop_after_jump) break;
  }
  if (log) std::fclose(log);
  if (stop_requested) {
    if (!write_file(o.out, export_onnx(ppo.actor(), ppo.actor_normalizer(), micro_duck_metadata(o.task)))) return 1;
    if (!save_checkpoint()) return 1;
    std::printf("stopped at iteration %d\n", ppo.iteration());
  }
  std::printf("wrote %s\n", o.out.c_str());
  return 0;
}
