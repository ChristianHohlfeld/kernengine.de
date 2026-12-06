// The case jobcase as a program of its project (kern/tools/build_native.sh --project --classes): the job of kind 3 is the
// Blueprint's (KERN_JOB_AS), registered by its class's glue - the engine runs it on its workers and gives what it wrote.
#include <chrono>
#include <cstdio>
#include <vector>
#include "kern/core/jobs.h"
int kern_main() { return 0; }
int main() {
  for (const bool threads : {true, false}) {
    kern::jobs::set_threads(threads);
    kern::jobs::reset();
    const std::vector<kern::u8> bytes{200, 100, 7, 255, 1};
    const kern::u32 id = kern::jobs::submit(3, bytes);
    std::vector<kern::u8> out;
    // (until it is done, at most 10 s: the engine's threads take their time - counting turns of this
    // loop would wait as long as the machine is fast)
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!kern::jobs::take(id, out) && std::chrono::steady_clock::now() < until) kern::jobs::pump(1);
    const kern::u32 sum = out.size() == 4 ? out[0] | (out[1] << 8) | (out[2] << 16) | (static_cast<kern::u32>(out[3]) << 24) : 0;
    if (sum != 563) {
      std::printf("FAIL the Blueprint's job of kind 3 (threads %d): %u bytes, sum %u, not 563\n", threads ? 1 : 0, static_cast<unsigned>(out.size()), sum);
      return 1;
    }
  }
  std::printf("ok   the Blueprint's job of kind 3 runs on the engine's workers and in its pump (563)\n");
  return 0;
}
