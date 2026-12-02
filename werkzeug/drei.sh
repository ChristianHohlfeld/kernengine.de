#!/bin/bash
# builds the Lehrer at scale 4, 16, 1 and runs the reference of each: $1 = prefix of the outputs
cd /home/claude/kernengine.de; B=/home/claude/build
for s in 4 16 1; do
  d=$B/lehrer; [ $s != 4 ] && d=$B/lehrer$s
  KERN_WALKER_SCALE=$s KERN_NATIVE=0 CXX=clang++ CC=clang kern/tools/lehrer.sh $d 2>&1 | grep -i "error" -A4
  ( $d/kern_lehrer --referenz $B/$1$s.json --policies kern/third_party/microduck >/dev/null 2>$B/$1$s.err; echo "run $s done" ) &
done
wait
echo ALL DONE
