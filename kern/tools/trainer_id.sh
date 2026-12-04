#!/usr/bin/env bash
# The trainer's id: 40 hex digits that are the same exactly when kern_lehrer is the same program.
#   kern/tools/trainer_id.sh [commit]          (default: HEAD)
#   kern/tools/trainer_id.sh --mag [commit]    the same kind of id over what runs on mag beside the
#                                              trainer: the service, the update and its units
# It is Git's hash over what kern_lehrer is built from at that commit (the engine's sources without
# the Studio and the app, Box3D, the mathematics, the robot's data, the trainer's own files) and the
# line trainer_flags= of lehrer.sh. The Studio, the Lehrer's service on mag and every checkpoint name
# their trainer by it: a release that changes none of this - the panel, a document, a script - leaves
# mag, a running training and its checkpoints as they are (docs/lehrer-mag.md).
set -euo pipefail
cd "$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
mag=0
if [ "${1:-}" = "--mag" ]; then mag=1; shift; fi
commit="${1:-HEAD}"
if ! git rev-parse --verify --quiet "$commit^{commit}" >/dev/null; then echo "trainer_id.sh: no such commit here: $commit" >&2; exit 1; fi
if [ "$mag" = 1 ]; then
  git ls-tree "$commit" -- kern/tools/lehrer_remote.py kern/tools/mag-lehrer-update.sh kern/tools/mag-lehrer.service \
    kern/tools/mag-lehrer-update.service kern/tools/mag-lehrer-update.timer kern/tools/mag-exclusive.py \
    kern/tools/trainer_id.sh kern/tools/lehrer.sh | git hash-object --stdin
  exit
fi
flags="$(git show "$commit:kern/tools/lehrer.sh" | grep -m1 '^trainer_flags=' || true)"
files="$(git ls-tree -r "$commit" -- kern/src kern/include kern/third_party/box3d kern/third_party/musl_math kern/third_party/microduck \
  kern/policies kern/tests/gl_stub.cpp kern/tests/gl_stub.h kern/tools/kern_lehrer.cpp kern/tools/lehrer_hip.hip |
  grep -v -E $'\tkern/src/(studio|app)/')"
# (before the line trainer_flags= existed the flags were those of 1)
printf '%s\n%s\n' "$files" "${flags:-trainer_flags=1}" | git hash-object --stdin
