// How long SpawnCity takes from its map tiles to a standing city - natively, on one thread, the same program built twice
// (tests/tempo/run.sh): from its project (the Blueprints as their C++ classes) and from its source. A measurement, no
// test: it says the times, so the two ways can be compared.
//
// The map: every tile the game asks for is the one tile file given (kachel.mjs: a tile as dense as a town centre's) -
// tiles=file://<it>, a template without {z}/{x}/{y}, which the engine's host natively reads from its file
// (kern/net/fetch.h); elevation is off (dem=0), the aerial images fail (natively no image is decoded). The jobs run in
// the frame's pump, one after another (jobs::set_threads(false)): the time is all on this thread and the same work on
// both ways.
//
//   tempo <tile.pbf> [frames]
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "kern/app/run.h"
#include "kern/core/jobs.h"
#include "kern/game/embedded.h"
#include "kern/game/program.h"

extern "C" kern::i32 kern_app_start(kern::i32 width, kern::i32 height);
extern "C" kern::i32 kern_app_frame(kern::f64 now_ms, kern::i32 page_hidden);
extern "C" void kern_app_stop();
extern "C" void kern_app_set_args(const char* text, kern::u32 length);
extern "C" const char* sc_hud(kern::u32* out_len);

int kern_main();
#ifndef SC_QUELLE
int kern_main() { return kern::run(kern::game::embedded_project()); }
#endif

using namespace kern;

namespace {
std::string text(const char* p, u32 n) { return p ? std::string(p, n) : std::string(); }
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
  if (argc < 2) { std::printf("usage: tempo <tile.pbf> [frames]\n"); return 1; }
  std::vector<u8> tile;
  if (FILE* f = std::fopen(argv[1], "rb")) {
    u8 buf[65536];
    for (std::size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) tile.insert(tile.end(), buf, buf + n);
    std::fclose(f);
  }
  if (tile.empty()) { std::printf("FAIL no tile in %s\n", argv[1]); return 1; }
  const int frames = argc > 2 ? std::atoi(argv[2]) : 60 * 600;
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
  const auto t0 = clock::now();
  double worst = 0;
  int frame = 0;
  bool placed = false;
  for (; frame < frames && !placed; ++frame) {
    const auto a = clock::now();
    u32 n = 0;
    kern_app_frame(frame * 1000.0 / 60, 0);
    const double ms = std::chrono::duration<double, std::milli>(clock::now() - a).count();
    if (ms > worst) worst = ms;
    placed = value_of(text(sc_hud(&n), n), "placed") == "true";
  }
  const double total = std::chrono::duration<double, std::milli>(clock::now() - t0).count();
  u32 n = 0;
  const std::string hud = text(sc_hud(&n), n);
  const std::string feed = value_of(hud, "feed");
  std::printf("%s after %d frames: %.0f ms in all, the worst frame %.0f ms, %s tiles given (%zu bytes each)\n",
              placed ? "placed" : "NOT placed", frame, total, worst, value_of(feed, "done").c_str(), tile.size());
  std::printf("tiles: %s\n", value_of(hud, "tiles").c_str());
  kern_app_stop();
  jobs::reset();
  return placed ? 0 : 1;
}
