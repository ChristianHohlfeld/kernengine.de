#!/usr/bin/env python3
"""Test-only timestep refinement of the unchanged closed-loop policy checks."""
from pathlib import Path
p=Path("kern/tests/test_main.cpp")
s=p.read_text()
a="""  if (actions) l.find(duck)->controller->actions = actions;
  f.world->sync(l);"""
b="""  if (actions) l.find(duck)->controller->actions = actions;
  // Diagnostic resolution only: no controller, mass, geometry or tolerance change.
  if (const char* n=std::getenv("KERN_AUDIT_SUBSTEPS")) {
    const int count=std::atoi(n);
    if (count!=16 && count!=32 && count!=64) std::abort();
    l.world.substeps=count;
  }
  f.world->sync(l);"""
if s.count(a)!=1:
    raise SystemExit("test harness changed; review refinement instrumentation")
p.write_text(s.replace(a,b))
