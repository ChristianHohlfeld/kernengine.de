// The case jobcase as a program of its project (kern/tools/build_native.sh --project --classes): the job of kind 3 is the
// Blueprint's (KERN_JOB_AS), registered by its class's glue - the engine runs it on its workers and gives what it wrote.
#include <chrono>
#include <cstdio>
#include <thread>
#include <vector>
#include "kern/core/jobs.h"
#include "kern/game/embedded.h"
#include "kern/game/runtime.h"
#include "kern/gfx/renderer.h"
int kern_main() { return 0; }
int main() {
  for (const bool threads : {true, false}) {
    kern::jobs::set_threads(threads);
    kern::jobs::reset();
    const std::vector<kern::u8> bytes{200, 100, 7, 255, 1};
    const kern::u32 id = kern::jobs::submit(3, bytes);
    std::vector<kern::u8> out;
    // (a job on a thread takes the time it takes: waited for up to a minute - a count of tries would end before a slow one)
  for (const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(60); !kern::jobs::take(id, out) && std::chrono::steady_clock::now() < end;) {
    kern::jobs::pump(1);
    if (kern::jobs::threads()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
    const kern::u32 sum = out.size() == 4 ? out[0] | (out[1] << 8) | (out[2] << 16) | (static_cast<kern::u32>(out[3]) << 24) : 0;
    if (sum != 563) {
      std::printf("FAIL the Blueprint's job of kind 3 (threads %d): %u bytes, sum %u, not 563\n", threads ? 1 : 0, static_cast<unsigned>(out.size()), sum);
      return 1;
    }
  }
  // (the world of the level runs the Blueprint as its class: its job stays the class's KERN_JOB - the page's workers get it,
  // the interpreter does not take it over - kern/game/interpreted_jobs.h)
  kern::Renderer renderer;
  kern::game::GameWorld world(renderer);
  world.set_project(&kern::game::embedded_project());
  if (!world.start_level("cases.klevel", kern::game::SimMode::simulate)) {
    std::printf("FAIL the level of the project does not start: %s\n", kern::last_error());
    return 1;
  }
  kern::jobs::set_threads(false);
  kern::jobs::set_external(true);
  kern::jobs::submit(3, {1, 2});
  const std::size_t handed = kern::jobs::take_queued().size();
  kern::jobs::set_external(false);
  world.stop();
  kern::jobs::reset();
  if (handed <= 4) {
    std::printf("FAIL the world of the level took over the class's job of kind 3 (it is not handed to the page's workers)\n");
    return 1;
  }
  std::printf("ok   the Blueprint's job of kind 3 runs on the engine's workers and in its pump (563), as the class's also where a world runs the level\n");
  return 0;
}
