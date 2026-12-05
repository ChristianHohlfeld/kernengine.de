// The trainer's id (docs/lehrer-mag.md, "Die Kennung des Trainers"): it says whether two builds of
// kern_lehrer train the same, not whether their sources are the same. Its part that computes is
// the behaviour probe here: a fixed run of what a training does on the CPU - every kind of task
// (recipe.h, task_kinds), the clean robot and the randomised one, the curricula, episodes that run
// out and episodes that end in a fall, every reward term, every randomised quantity, an episode
// saved and replayed as a checkpoint does it. Its other part, the learner (PPO, the network, the
// GPU's kernels), is compared by its sources and its settings, not run: a GPU need not compute the
// same bits as a CPU (kern_lehrer --kennung puts them together).
#pragma once

#include <string>
#include <vector>

#include "kern/core/base.h"

namespace kern::lehrer {

struct BehaviourProbe {
  /// One line per task the probe ran: its name, episodes, control ticks, how its episodes ended,
  /// and the hash over everything it computed (FNV-1a 64 over the exact bits).
  std::vector<std::string> lines;
  /// The hash over all of them.
  u64 hash = 0;
  /// What the probe did not touch although the training can: a randomised quantity never drawn
  /// from a range, a reward term that never gave anything, a kind of task it did not run; and
  /// what it met that nobody declared (a reward term). Empty when the probe covers the training.
  std::vector<std::string> missing;
  /// How often the probe touched each of them (the least first): how far it is from missing one.
  std::vector<std::string> margins;
  /// An episode saved in the middle and replayed (DuckEnv::save_episode / load_episode, what
  /// continuing a checkpoint does) went on bit for bit as the one that was not saved.
  bool replay_ok = false;
};

/// Runs the probe (deterministic: the same build gives the same result on any machine and any
/// number of threads; it runs its tasks on `threads` threads, 0: one per task).
BehaviourProbe behaviour_probe(i32 threads = 0);

}  // namespace kern::lehrer
