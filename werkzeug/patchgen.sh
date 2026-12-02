#!/bin/bash
# regenerates kern-armature.patch from the vendored tree against pristine upstream c49bcc6: the
# armature's files in their order, then every other changed file; and proves that upstream plus
# the patch is the vendored tree.
set -e
cd /home/claude/kernengine.de/kern/third_party/box3d
first="include/box3d/types.h include/box3d/box3d.h src/joint.h src/joint.c src/revolute_joint.c"
rest=$( (cd /home/claude/ref/box3d && ls include/box3d/*.h src/*.c src/*.h src/*.inl) | grep -v -x -F "$(echo $first | tr ' ' '\n')")
: > /tmp/new.patch
for f in $first $rest; do
  [ -f "$f" ] || continue
  diff -u --label a/$f --label b/$f /home/claude/ref/box3d/$f $f >> /tmp/new.patch || true
done
cp /tmp/new.patch kern-armature.patch
rm -rf /tmp/b3check && mkdir -p /tmp/b3check && cp -r /home/claude/ref/box3d/include /home/claude/ref/box3d/src /tmp/b3check/
(cd /tmp/b3check && patch -s -p1 < /home/claude/kernengine.de/kern/third_party/box3d/kern-armature.patch)
for d in include/box3d src; do for f in $(ls $d); do cmp -s $d/$f /tmp/b3check/$d/$f || { echo "DIFFERS: $d/$f"; exit 1; }; done; done
echo "patch ok: $(grep -c '^--- a/' kern-armature.patch) files, $(grep -c KERN kern-armature.patch) KERN marks"
