#!/usr/bin/env bash
set -e
cd /home/claude/kernengine.de
KERN_NATIVE=0 CXX=clang++ CC=clang kern/tools/lehrer.sh /home/claude/build/lehrer > /home/claude/build/lehrer.log 2>&1 || { tail -20 /home/claude/build/lehrer.log; exit 1; }
/home/claude/scratch/tb.sh
