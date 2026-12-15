// How long SpawnCity takes from its map tiles to a standing city - natively, on one thread, the same program built three
// times (tests/tempo/run.sh): from its project with the Blueprints as their C++ classes, from its project with every
// Blueprint in the interpreter, and from its source. It says the times; run.sh compares the ways (grenzen.txt).
//
// The map: every tile the game asks for is the one tile file given (kachel.mjs: a tile as dense as a town centre's) -
// tiles=file://<it>, a template without {z}/{x}/{y}, which the engine's host natively reads from its file
// (kern/net/fetch.h); elevation is off (dem=0), the aerial images fail (natively no image is decoded). The jobs run in
// the frame's pump, one after another (jobs::set_threads(false)): the time is all on this thread and the same work on
// both ways.
//
//   tempo <tile.pbf> [frames] [seconds]      (at most so many frames - default 36 000 - and seconds - default 900)
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "kern/app/run.h"
#include "kern/core/jobs.h"
#include "kern/game/embedded.h"
#include "kern/game/program.h"
#include "kern/logic/logic.h"

extern "C" kern::i32 kern_app_start(kern::i32 width, kern::i32 height);
extern "C" kern::i32 kern_app_frame(kern::f64 now_ms, kern::i32 page_hidden);
extern "C" void kern_app_stop();
extern "C" void kern_app_set_args(const char* text, kern::u32 length);
int kern_main();
#ifdef SC_QUELLE
extern "C" const char* sc_hud(kern::u32* out_len);
#else
int kern_main() { return kern::run(kern::game::embedded_project()); }
#endif

using namespace kern;

namespace {
// The game's HUD as text: from the source its C function, from the project the App's function of that name - which
// answers on every tier the App runs on (its class, the interpreter). (sc_hud writes the length it returns: it is
// called first, on its own - an argument list beside it would read the length in an order C++ leaves open.)
std::string hud_text() {
#ifdef SC_QUELLE
  u32 n = 0;
  const char* p = sc_hud(&n);
  return p ? std::string(p, n) : std::string();
#else
  logic::Runtime* rt = kern::detail::process_program().program.runtime();
  if (!rt) return "";
  for (const auto& in : rt->instances())
    if (in->name() == "SpawnCity") {
      std::vector<logic::Value> args, res;
      if (in->call("sc_hud", args, res) && !res.empty()) return res[0].as_text();
    }
  return "";
#endif
}
std::string value_of(const std::string& json, const char* name) {
  const std::string k = std::string("\"") + name + "\":";
  const std::size_t at = json.find(k);
  if (at == std::string::npos) return "";
  std::size_t end = at + k.size();
  int depth = 0;
  for (; end < json.size(); ++end) {
    const char c = json[end];
    if (c == '{' || c == '[') ++depth;
    else if ((c == '}' || c == ']') && depth-- == 0) break;
    else if (c == ',' && depth == 0) break;
  }
  return json.substr(at + k.size(), end - at - k.size());
}
}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) { std::printf("usage: tempo <tile.pbf> [frames] [seconds]\n"); return 1; }
  std::vector<u8> tile;
  if (FILE* f = std::fopen(argv[1], "rb")) {
    u8 buf[65536];
    for (std::size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) tile.insert(tile.end(), buf, buf + n);
    std::fclose(f);
  }
  if (tile.empty()) { std::printf("FAIL no tile in %s\n", argv[1]); return 1; }
  const int frames = argc > 2 ? std::atoi(argv[2]) : 60 * 600;
  const double seconds = argc > 3 ? std::atof(argv[3]) : 900;
  jobs::set_threads(false);
  jobs::reset();
  char full[4096];
  if (!realpath(argv[1], full)) { std::printf("FAIL %s: no such file\n", argv[1]); return 1; }
  const std::string args = std::string("dem=0&mobile=0&tiles=file://") + full;
  kern_app_set_args(args.c_str(), static_cast<u32>(args.size()));
  using clock = std::chrono::steady_clock;
  const auto begun = clock::now();
  if (kern_main() != 0 || !kern_app_start(320, 240)) { std::printf("FAIL the game does not start: %s\n", last_error()); return 1; }
  std::printf("started in %.0f ms (the program and its level)\n", std::chrono::duration<double, std::milli>(clock::now() - begun).count());
#ifndef SC_QUELLE
  if (logic::Runtime* rt = kern::detail::process_program().program.runtime()) {   // (where the Blueprints run)
    std::map<std::string, int> tiers;
    for (const auto& in : rt->instances()) tiers[in->tier()]++;
    for (const auto& [tier, count] : tiers) std::printf("tier %s: %d Blueprints\n", tier.c_str(), count);
  }
#endif
  const auto t0 = clock::now();
  double worst = 0;
  int frame = 0;
  bool placed = false;
  for (; frame < frames && !placed && std::chrono::duration<double>(clock::now() - t0).count() < seconds; ++frame) {
    const auto a = clock::now();
    kern_app_frame(frame * 1000.0 / 60, 0);
    const double ms = std::chrono::duration<double, std::milli>(clock::now() - a).count();
    if (ms > worst) worst = ms;
    placed = value_of(hud_text(), "placed") == "true";
  }
  const double total = std::chrono::duration<double, std::milli>(clock::now() - t0).count();
  const std::string hud = hud_text();
  const std::string feed = value_of(hud, "feed");
  std::printf("%s after %d frames: %.0f ms in all, the worst frame %.0f ms, %s tiles given (%zu bytes each)\n",
              placed ? "placed" : "NOT placed", frame, total, worst, value_of(feed, "done").c_str(), tile.size());
  std::printf("tiles: %s\n", value_of(hud, "tiles").c_str());
  kern_app_stop();
  jobs::reset();
  return placed ? 0 : 1;
}
