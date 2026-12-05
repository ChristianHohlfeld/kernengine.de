// The jobs of Blueprints the interpreter runs (kern/core/jobs.h define_here): what a program (kern/game/program.h) and a
// world (kern/game/runtime.h GameWorld) define while they run.
#pragma once

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "kern/core/base.h"

namespace kern {
namespace logic {
struct Graph;
}
namespace game {

/// The jobs (logic::Function::job, KERN_JOB_AS) of Blueprints the interpreter runs: the class of a Blueprint is a
/// KERN_JOB of the program (its glue); a Blueprint in the interpreter has its jobs from the program or world that runs it,
/// defined while it runs (jobs::define_here). Each call of a job runs the function on an object of its Blueprint of its
/// own - a runtime of its own, with the libraries as they were when the jobs were defined (a copy: a job runs on any
/// thread, and a level may change while one runs) - and gives what it put into its first input, as the class's does.
/// Has the graph a job (a function of a kind of the engine's jobs - Function::job)?
bool has_jobs(const logic::Graph& graph);

class InterpretedJobs {
 public:
  using Named = std::vector<std::pair<std::string, const logic::Graph*>>;
  InterpretedJobs() = default;
  ~InterpretedJobs() { clear(); }
  InterpretedJobs(const InterpretedJobs&) = delete;
  InterpretedJobs& operator=(const InterpretedJobs&) = delete;
  /// Defines the jobs of `blueprints` (their names and graphs); `libraries`: every Blueprint they may find by name.
  void define(const Named& blueprints, const Named& libraries, u32 budget);
  /// Their kinds are defined no more (when it returns, none of them runs on a thread any more).
  void clear();
  bool empty() const { return kinds_.empty(); }

  struct Held;   // (what the jobs run on: the copies of the graphs - program.cpp)

 private:
  std::shared_ptr<const Held> held_;
  std::vector<u32> kinds_;
};

}  // namespace game
}  // namespace kern
