// SpawnCity, played natively as a program of the engine (kern/tools/build_native.sh, kern/docs/app.md 7.): the app runs
// on the engine's app runtime (kern_app_start, kern_app_frame) with a fixed frame time and gets ONLY keys (kern_app_key)
// and the page's commands and questions - the game's exports sc_command and sc_hud -, as the page gives them. An autopilot
// presses the keys: it waits until the drone stands, puts it at the start (RESET), arms it (R), climbs (Space), flies
// forward (W), turns (the right arrow) and lands (R in the air).
//
// The program is built twice from the same file (tests/wege/run.sh):
//   - the project: `kern::run(kern::game::embedded_project())` - the App is the program Blueprint SpawnCity of
//     level/spawncity.kproject, compiled in as its C++ class with every other Blueprint of the project (--classes): no
//     source of src/ is in the program;
//   - the source (SC_QUELLE): the game as kern/games/spawncity/build.sh builds it - src/main.cpp and the files beside it.
// Each writes its flight - one line a second: what sc_hud says - into a file; run.sh compares the two, line for line.
//
//   spiel_wege --ergebnis <file> [--spur]
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "kern/app/run.h"
#include "kern/core/jobs.h"
#include "kern/game/embedded.h"
#include "kern/game/program.h"
#include "kern/input/actions.h"

extern "C" kern::i32 kern_app_start(kern::i32 width, kern::i32 height);
extern "C" kern::i32 kern_app_frame(kern::f64 now_ms, kern::i32 page_hidden);
extern "C" void kern_app_key(kern::u32 key, kern::i32 down);
extern "C" void kern_app_stop();
extern "C" void kern_app_set_args(const char* text, kern::u32 length);
// the game's exports (src/main.cpp - in the project: functions of the Blueprint SpawnCity, exported by its class)
extern "C" const char* sc_hud(kern::u32* out_len);
extern "C" const char* sc_command(const char* text, kern::u32 length, kern::u32* out_len);

int kern_main();   // (the program's entry: it hands the engine the App - kern::run)
#ifndef SC_QUELLE
// The program's entry (the source's is src/main.cpp's): the project alone - its App is its program Blueprint.
int kern_main() { return kern::run(kern::game::embedded_project()); }
#endif

using namespace kern;

namespace {

constexpr long long kStartStep = 4800;   // (20 s of the simulation at 240 steps a second: the stand-in town stands long before)

bool held[static_cast<u32>(Key::count)] = {};
void key(Key k, bool down) {
  if (held[static_cast<u32>(k)] == down) return;
  held[static_cast<u32>(k)] = down;
  kern_app_key(static_cast<u32>(k), down ? 1 : 0);
}

std::string hud() {
  u32 n = 0;
  const char* p = sc_hud(&n);
  return p ? std::string(p, n) : std::string();
}
std::string command(const char* text) {
  u32 n = 0;
  const char* p = sc_command(text, static_cast<u32>(std::strlen(text)), &n);
  return p ? std::string(p, n) : std::string();
}
/// The value of a key of the HUD's JSON as its text ("" if it is not there): `"placed":true` -> "true".
std::string value_of(const std::string& json, const char* name) {
  const std::string k = std::string("\"") + name + "\":";
  const std::size_t at = json.find(k);
  if (at == std::string::npos) return "";
  std::size_t end = at + k.size();
  int depth = 0;
  bool text = false;
  for (; end < json.size(); ++end) {
    const char c = json[end];
    if (text) { if (c == '"' && json[end - 1] != '\\') text = false; continue; }
    if (c == '"') text = true;
    else if (c == '{' || c == '[') ++depth;
    else if ((c == '}' || c == ']') && depth-- == 0) break;
    else if (c == ',' && depth == 0) break;
  }
  return json.substr(at + k.size(), end - at - k.size());
}

}  // namespace

int main(int argc, char** argv) {
  const char* result = nullptr;
  bool trace = false;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--ergebnis") && i + 1 < argc) result = argv[++i];
    else if (!std::strcmp(argv[i], "--spur")) trace = true;
  }
  // (the jobs of the city run in the frame's pump, in the order they came - as on a page without workers: every run the same)
  jobs::set_threads(false);
  jobs::reset();
  const char* args = "offline=1&dem=0&mobile=0";
  kern_app_set_args(args, static_cast<u32>(std::strlen(args)));
  if (kern_main() != 0) {
    std::printf("FAIL kern_main: %s\n", last_error());
    return 1;
  }
  if (!kern_app_start(320, 240)) {
    std::printf("FAIL the game does not start: %s\n", last_error());
    return 1;
  }
  std::vector<std::string> lines;
  const double ms = 1000.0 / 60;
  int placed_at = -1;
  bool armed_high = false, down = false;
  double top = -1e9, alt0 = 0;
  for (int frame = 0; frame < 60 * 400; ++frame) {
    const double t = placed_at < 0 ? -1 : (frame - placed_at) / 60.0;
    if (placed_at >= 0) {
      key(Key::r, (t > 3.0 && t < 3.05) || (t > 22.0 && t < 22.05));   // arm after the calibration, land at the end
      key(Key::space, t > 4.0 && t < 7.0);                             // climb
      key(Key::w, t > 8.0 && t < 16.0);                                // forward
      key(Key::right, t > 12.0 && t < 13.0);                           // a turn
    }
    kern_app_frame(frame * ms, 0);
    const std::string h = hud();
    // (when the stand-in town stands depends on the machine - it is built in slices of the frame's time; what the drone
    // collides with does not. Two seconds after it stands RESET puts it anew at the start: from there every run is the same)
    if (placed_at < 0) {
      if (value_of(h, "placed") != "true") continue;
      // (RESET puts the drone at the start, but the flight controller's clocks run on - its sensors and its motor frames are
      // read every so many steps: the flight depends on the step RESET comes at. So it comes at a fixed step of the
      // simulation, the same on every way and every machine - kStartStep, by which the town stands everywhere.)
      const long long steps = std::atoll(value_of(h, "steps").c_str());
      if (steps < kStartStep) continue;
      if (steps != kStartStep) {
        std::printf("FAIL the drone stood only at step %lld - after step %lld, where the flight begins on every machine\n", steps, kStartStep);
        return 1;
      }
      command("reset");
      placed_at = frame;
      alt0 = std::atof(value_of(hud(), "alt").c_str());
      continue;
    }
    const double alt = std::atof(value_of(h, "alt").c_str());
    if (alt - alt0 > top) top = alt - alt0;
    const std::string drone = value_of(h, "drone");
    const bool armed = value_of(drone, "armed") == "true";
    if (t > 15 && t < 16 && armed && alt - alt0 > 3) armed_high = true;
    if ((frame - placed_at) % 60 == 0) {
      // one line a second: where the drone is and what it does, as the page is told (the times of the city's work and the
      // frame rate are the machine's - not in the line)
      std::string line = std::to_string(frame - placed_at);
      for (const char* k : {"x", "y", "alt", "agl", "speed", "vz"}) line += " " + std::string(k) + "=" + value_of(h, k);
      line += " steps=" + std::to_string(std::atoll(value_of(h, "steps").c_str()) - kStartStep);   // (since the start of the flight)
      line += " drone=" + drone + " ctl=" + value_of(value_of(h, "ctl"), "sticks");
      lines.push_back(line);
      if (trace) std::printf("%s\n", line.c_str());
    }
    if (t > 40) {
      down = !armed && alt - alt0 < 0.5;
      break;
    }
  }
  kern_app_stop();
  jobs::reset();
  int fails = 0;
  auto check = [&](bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++fails;
  };
  check(placed_at >= 0, "the drone stands on the ground of the stand-in town");
  check(top > 3, "it climbs more than 3 m");
  check(armed_high, "it is armed and high while it flies forward");
  check(down, "it is down and disarmed after the landing");
  check(lines.size() >= 40, "the flight has a line for each of its seconds");
  if (result) {
    FILE* f = std::fopen(result, "w");
    if (!f) { std::printf("FAIL cannot write %s\n", result); return 1; }
    for (const std::string& l : lines) std::fprintf(f, "%s\n", l.c_str());
    std::fclose(f);
  }
  std::printf("%d lines, top %.2f m, %d failures\n", static_cast<int>(lines.size()), top, fails);
  return fails ? 1 : 0;
}
