#!/usr/bin/env bash
# The trainer's id is sharp (docs/lehrer-mag.md, "Die Kennung des Trainers"): a deliberate change to
# the physics, a reward, the randomisation or the learner changes it; a change that leaves what a
# training computes as it was - a renamed variable, a comment, a tool beside the training, the
# Studio - does not. In a copy of this commit, each change built (only what it touches is compiled
# again) and its id compared with the unchanged build's. Run from the repository:
#   kern/tests/kennung_test.sh [work-dir]
set -euo pipefail
repo="$(cd "$(dirname "$0")/../.." && pwd)"
work="${1:-$(mktemp -d)}"
mkdir -p "$work"
work="$(cd "$work" && pwd)"
fail() { echo "FAILED: $*" >&2; exit 1; }
rm -rf "$work/kern-copy"
git clone --quiet --no-hardlinks "$repo" "$work/kern-copy"
cd "$work/kern-copy"
# (the copy of exactly what is checked out, also what is not committed yet)
(cd "$repo" && git diff HEAD) | git apply --allow-empty
build() { kern/tools/lehrer.sh "$work/build" >> "$work/build.log" 2>&1 || { tail -20 "$work/build.log"; fail "build: $1"; }; }
id() { kern/tools/trainer_id.sh "$work/build/kern_lehrer"; }
echo "building (CPU) ..."
build "unchanged"
base="$(id)"
echo "unchanged: $base"
[[ "$base" =~ ^[a-f0-9]{40}$ ]] || fail "no id"
# change <expect: same|other> <what> <file> <line as it is> <line changed>
change() {
  local expect="$1" what="$2" file="$3" old="$4" new="$5"
  grep -qF -- "$old" "$file" || fail "$what: the line is not in $file: $old"
  cp "$file" "$work/before"
  python3 - "$file" "$old" "$new" <<'PY'
import sys
path, old, new = sys.argv[1:4]
text = open(path).read()
assert text.count(old) == 1, (path, old)
open(path, "w").write(text.replace(old, new))
PY
  build "$what"
  local got
  got="$(id)"
  cp "$work/before" "$file"   # (as it was: its mtime is new, so the next build compiles it again)
  if [ "$expect" = same ]; then
    [ "$got" = "$base" ] || fail "$what changed the id ($got), but training computes the same"
    echo "  same id:    $what"
  else
    [ "$got" != "$base" ] || fail "$what left the id as it was, but training computes otherwise"
    echo "  another id: $what ($got)"
  fi
}
echo "what changes what a training computes:"
change other "physics: the servos' friction (walker.cpp)" kern/src/game/walker.cpp \
  'constexpr f32 kServoFriction = 0.0048f;' 'constexpr f32 kServoFriction = 0.0049f;'
# (upwards: MuJoCo takes the larger of two frictions, and every part of the duck has 1 - a floor below
# that leaves training as it was; the soles' priority 1 makes theirs the only one anyway)
change other "physics: the training floor's friction (duck_env.cpp)" kern/src/lehrer/duck_env.cpp \
  'l.world.ground_friction = 1.0f;' 'l.world.ground_friction = 1.05f;'
change other "reward: a keyframe motion's pose term (motion.cpp)" kern/src/lehrer/motion.cpp \
  '12.0f * kern::dm::exp(-pose_error' '12.5f * kern::dm::exp(-pose_error'
change other "reward: standing upright (tasks.cpp)" kern/src/lehrer/tasks.cpp \
  'r.add("upright", 2, upright(p));' 'r.add("upright", 2.5f, upright(p));'
change other "randomisation: a keyframe motion's start (motion.cpp)" kern/src/lehrer/motion.cpp \
  's.yaw = rng.uniform(-10.0f, 10.0f);' 's.yaw = rng.uniform(-12.0f, 12.0f);'
change other "randomisation: the gyro's noise (env.h)" kern/include/kern/lehrer/env.h \
  'f32 gyro = 0.03f,' 'f32 gyro = 0.031f,'
change other "learner: the motion's first action noise (recipe.cpp)" kern/src/lehrer/recipe.cpp \
  '    r.ppo.init_std = 0.12f;' '    r.ppo.init_std = 0.13f;'
change other "learner: PPO's source (ppo.cpp)" kern/src/lehrer/ppo.cpp \
  '#include "kern/lehrer/ppo.h"' '#include "kern/lehrer/ppo.h"  // (a remark)'
change other "learner: the GPU's kernels (lehrer_hip.hip)" kern/tools/lehrer_hip.hip \
  '#include "kern/lehrer/hip_dense.h"' '#include "kern/lehrer/hip_dense.h"  // (a remark)'
echo "what leaves it as it was:"
change same "a renamed variable in a task (tasks.cpp)" kern/src/lehrer/tasks.cpp \
  'const f32 ph = phase(t.step), dz = p.position.z - z0_, up = upright(p);' \
  'const f32 phase_now = phase(t.step), dz = p.position.z - z0_, up = upright(p);
    const f32 ph = phase_now;'
change same "a comment in the environment (duck_env.cpp)" kern/src/lehrer/duck_env.cpp \
  '#include "kern/lehrer/checkpoint.h"' '#include "kern/lehrer/checkpoint.h"  // (a remark)'
change same "a tool beside the training (kern_lehrer.cpp: the reference)" kern/tools/kern_lehrer.cpp \
  '#include "kern/lehrer/spielen.h"' '#include "kern/lehrer/spielen.h"  // (a remark)'
echo "the trainer's id is sharp: passed"
