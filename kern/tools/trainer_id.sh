#!/usr/bin/env bash
# The trainer's id: 40 hex digits that are the same exactly when two builds of kern_lehrer train the
# same (docs/lehrer-mag.md, "Die Kennung des Trainers").
#   kern/tools/trainer_id.sh path/to/kern_lehrer   the id of that build: Git's hash over what
#                                                  `kern_lehrer --kennung` prints - its behaviour
#                                                  probe (run: the robot, every task, its rewards and
#                                                  randomisation) and its learner (compared: the
#                                                  learning settings and the learner's sources)
#   kern/tools/trainer_id.sh --mag [commit]        the id of what runs on mag beside the trainer: the
#                                                  service, the update and its units, its report, the standing
#                                                  order, one's own servos (kern/servos) - and the trainer's
#                                                  sources (--quelle) (Git's hash)
#   kern/tools/trainer_id.sh --quelle [commit]     the trainer's sources (Git's hash): a change that
#                                                  computes the same but faster keeps the id above,
#                                                  and mag builds it all the same
# The Studio (the CI's build of it), the Lehrer's service on mag (mag's own build) and every
# checkpoint name their trainer by it. It does not care which commit a build is of: a release that
# leaves what training computes as it was leaves mag, a running or a paused training and its
# checkpoints as they are.
set -euo pipefail
cd "$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
quelle() {
  git ls-tree "$1" -- kern/src kern/include kern/third_party kern/tests/gl_stub.cpp kern/tools/kern_lehrer.cpp \
    kern/tools/lehrer_train.cpp kern/tools/lehrer_train.h kern/tools/lehrer_hip.hip kern/tools/lehrer_kennung.cpp | git hash-object --stdin
}
if [ "${1:-}" = "--quelle" ]; then
  commit="${2:-HEAD}"
  if ! git rev-parse --verify --quiet "$commit^{commit}" >/dev/null; then echo "trainer_id.sh: no such commit here: $commit" >&2; exit 1; fi
  quelle "$commit"
  exit
fi
if [ "${1:-}" = "--mag" ]; then
  commit="${2:-HEAD}"
  if ! git rev-parse --verify --quiet "$commit^{commit}" >/dev/null; then echo "trainer_id.sh: no such commit here: $commit" >&2; exit 1; fi
  { quelle "$commit"; git ls-tree "$commit" -- kern/tools/lehrer_remote.py kern/tools/mag-lehrer-update.sh kern/tools/mag-lehrer.service \
    kern/tools/mag-lehrer-update.service kern/tools/mag-lehrer-update.timer kern/tools/mag-exclusive.py kern/tools/mag-root-install.sh \
    kern/tools/trainer_id.sh kern/tools/lehrer.sh kern/tools/mag-auftrag.json kern/tools/pollen_pruefen.py kern/tools/mag-bericht.sh kern/tools/mag_netz.py \
    kern/tools/mag-gesund.sh kern/tools/mag-schutz kern/servos; } | git hash-object --stdin
  exit
fi
binary="${1:-}"
if [ -z "$binary" ] || [ ! -x "$binary" ]; then echo "usage: trainer_id.sh path/to/kern_lehrer | --mag [commit] | --quelle [commit]" >&2; exit 2; fi
text="$(mktemp)"
trap 'rm -f "$text"' EXIT
# (the probe says on stderr what it does not cover, and then gives no id)
"$binary" --kennung > "$text"
git hash-object "$text"
