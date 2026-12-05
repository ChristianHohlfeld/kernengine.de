#!/usr/bin/env bash
# Every duck of a training has a physics world of its own, however many there are (mag trains
# thousands: workers x 64). Box3D's default table holds 128 worlds; past it a duck had none, its
# episodes ended at the first tick and the training learnt from nothing (measured: 256 ducks, the
# velocity task's first iteration, mean episode 1.1 ticks against 22.4 with 64). Usage:
#   kern/tests/lehrer_viele_enten_test.sh path/to/kern_lehrer
set -euo pipefail
lehrer="$1"
work="$(mktemp -d)"; trap 'rm -rf "$work"' EXIT
cd "$work"
length() {
  "$lehrer" --task velocity --iterations 1 --envs "$1" --threads 2 --seed 1 --out n.onnx | awk '$1 == "it" { for (i = 1; i < NF; ++i) if ($i == "len") print $(i + 1) }'
}
for n in 64 300; do
  len="$(length "$n")"
  echo "$n ducks: mean episode $len ticks"
  awk -v l="$len" 'BEGIN { exit !(l > 10) }' || { echo "FAIL: $n ducks, episodes of $len ticks: a duck has no world" >&2; exit 1; }
done
# More ducks than the build's worlds: refused, not trained on nothing.
if "$lehrer" --task velocity --iterations 1 --envs 9000 --threads 2 --seed 1 --out n.onnx > out.txt 2>&1; then
  echo "FAIL: 9000 ducks were not refused" >&2; exit 1
fi
grep -q 'physics worlds' out.txt || { cat out.txt >&2; echo "FAIL: the refusal does not say why" >&2; exit 1; }
echo "ok: every duck has a world; too many are refused"
