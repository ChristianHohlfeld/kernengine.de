// The case jobcase as a program of its project with its Blueprints in the interpreter (kern/tools/build_native.sh
// --project, no --classes): the job of kind 3 is the function of the level's Blueprint (KERN_JOB_AS), which no class
// registers - the world that runs the level (kern::game::GameWorld) defines it while its logic runs, run by the
// interpreter (jobs::define_here, kern/game/interpreted_jobs.h). The same sum as the class's (jobcase_run.cpp), on the
// engine's workers and in its pump; after the world's stop the kind is defined no more.
#include <chrono>
#include <cstdio>
#include <thread>
#include <vector>
#include "kern/core/jobs.h"
#include "kern/game/embedded.h"
#include "kern/game/runtime.h"
#include "kern/gfx/renderer.h"

namespace {
kern::u32 sum_of(const std::vector<kern::u8>& bytes, std::size_t& length) {
  const kern::u32 id = kern::jobs::submit(3, bytes);
  std::vector<kern::u8> out;
  // (a job on a thread takes the time it takes: waited for up to a minute - a count of tries would end before a slow one)
  for (const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(60); !kern::jobs::take(id, out) && std::chrono::steady_clock::now() < end;) {
    kern::jobs::pump(1);
    if (kern::jobs::threads()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  length = out.size();
  return out.size() == 4 ? out[0] | (out[1] << 8) | (out[2] << 16) | (static_cast<kern::u32>(out[3]) << 24) : 0;
}
}  // namespace

int kern_main() { return 0; }
int main() {
  kern::Renderer renderer;   // (not started: the world draws nothing here)
  kern::game::GameWorld world(renderer);
  world.set_project(&kern::game::embedded_project());
  if (!world.start_level("cases.klevel", kern::game::SimMode::simulate)) {
    std::printf("FAIL the level of the project does not start: %s\n", kern::last_error());
    return 1;
  }
  for (const bool threads : {true, false}) {
    kern::jobs::set_threads(threads);
    kern::jobs::reset();
    std::size_t length = 0;
    const kern::u32 sum = sum_of({200, 100, 7, 255, 1}, length);
    if (sum != 563) {
      std::printf("FAIL the interpreter's job of kind 3 (threads %d): %u bytes, sum %u, not 563\n", threads ? 1 : 0, static_cast<unsigned>(length), sum);
      return 1;
    }
  }
  // (with the page's workers the job stays here: the workers' module would not know it)
  kern::jobs::set_threads(false);
  kern::jobs::set_external(true);
  const kern::u32 id = kern::jobs::submit(3, {1, 2});
  const std::vector<kern::u8>& handed = kern::jobs::take_queued();
  std::vector<kern::u8> out;
  for (int k = 0; k < 1000 && !kern::jobs::take(id, out); ++k) kern::jobs::pump(1);
  kern::jobs::set_external(false);
  if (handed.size() != 4 || out.size() != 4 || out[0] != 3) {
    std::printf("FAIL with the page's workers the interpreter's job is not run here (%u bytes handed out, %u bytes back)\n", static_cast<unsigned>(handed.size()), static_cast<unsigned>(out.size()));
    return 1;
  }
  world.stop();
  std::size_t length = 0;
  sum_of({1}, length);
  if (length != 0) {
    std::printf("FAIL after the world's stop its job of kind 3 still runs (%u bytes)\n", static_cast<unsigned>(length));
    return 1;
  }
  std::printf("ok   the interpreter runs the Blueprint's job of kind 3 while the world runs (563), here with the page's workers, and not after its stop\n");
  return 0;
}
