#!/bin/bash
# streu.sh <binary> <prefix>: 9 runs with start heights +0..0.8 mm
B=/home/claude/build
for k in 0 1 2 3 4 5 6 7 8; do
  ( KERN_DZ=$(python3 -c "print(${BASE:-0}+$k*0.1)") $1 --referenz $B/$2_$k.json --policies /home/claude/kernengine.de/kern/third_party/microduck >/dev/null 2>&1 ) &
  if (( k % 3 == 2 )); then wait; fi
done
wait
