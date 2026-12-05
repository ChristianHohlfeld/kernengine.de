// kern_lehrer --kennung: the text the trainer's id is made of (docs/lehrer-mag.md, "Die Kennung des
// Trainers"; kern/tools/trainer_id.sh hashes it). lehrer.sh compiles this file in every build with
// KERN_LERNER_QUELLE, the hash over the learner's sources it computes then.
#include <cstdio>
#include <string>

#include "kern/lehrer/kennung.h"
#include "kern/lehrer/recipe.h"

#ifndef KERN_LERNER_QUELLE
#error "built by kern/tools/lehrer.sh only (KERN_LERNER_QUELLE: the hash over the learner's sources)"
#endif

namespace kern::lehrer {

int print_kennung(i32 threads) {
  const BehaviourProbe p = behaviour_probe(threads);
  if (!p.missing.empty()) {
    std::fprintf(stderr, "the probe does not cover the training (kern/src/lehrer/kennung.cpp); no id:\n");
    for (const std::string& m : p.missing) std::fprintf(stderr, "  %s\n", m.c_str());
    for (const std::string& l : p.lines) std::fprintf(stderr, "  (%s)\n", l.c_str());
    return 1;
  }
  // (how close it came to missing one: stderr, for whoever widens the probe)
  std::fprintf(stderr, "the probe's least touched:");
  for (std::size_t i = 0; i < p.margins.size() && i < 8; ++i) std::fprintf(stderr, "%s %s", i ? "," : "", p.margins[i].c_str());
  std::fprintf(stderr, "\n");
  // What it computes (the CPU's part of a training), run.
  for (const std::string& l : p.lines) std::printf("%s\n", l.c_str());
  std::printf("verhalten %016llx\n", static_cast<unsigned long long>(p.hash));
  // How it learns, compared: each kind of task's settings, and the learner's sources.
  for (const TaskKind& k : task_kinds()) std::printf("rezept %s %s\n", k.name, recipe_text(recipe_for(k.probe.front())).c_str());
  std::printf("lerner %s\n", KERN_LERNER_QUELLE);
  return 0;
}

}  // namespace kern::lehrer
