#!/usr/bin/env bash
# From the measurement drives of one's own servo to a servo the stack trains on
# (docs/kalibrierung.md, "Der eigene Fit"):
#
#   kern/tools/servo_fit.sh LOGS NAME [--trials N] [--validierung P] [--lehrer kern_lehrer] [--out FILE]
#
#   LOGS   the folder kern_robotd --messfahrt --trajektorie alle wrote (BAM's raw logs: 20 drives,
#          five trajectories at each of P 4, 8, 16, 32 - "brutal" among them, the one that holds the
#          servo at its voltage's limit; without it the stall torque stays open)
#   NAME   the servo's name in the stack: lower-case letters, digits, '-' (e.g. hd1910-chris)
#
# What it does, each step with the tool that defines it:
#   1. Rhoban BAM (the commit tools/referenz/quelle.json pins, its packages as pinned there) resamples
#      the drives (bam.process, 5 ms) and identifies the servo on the STS3215's firmware law with its
#      friction model m6 (bam.fit: CMA-ES, --trials tries; 100000 is BAM's own default). The
#      firmware's goal ramp is not fitted but set to "none" (max_velocity 100 rad/s), as in the fits
#      the stack trains on (XgoDuck's 1910_m6.json files say exactly 100.0) and as the drives are
#      recorded: kern_robotd --messfahrt frees the servo's running speed. Fitted with the rest, it
#      keeps the search from converging (measured: 0.22 rad after 20000 tries, against 0.03 rad
#      after 2500 with it set - docs/kalibrierung.md). The drives of one P (--validierung, 8: between
#      the gains beside the robot's own) are held back - BAM's own --validation_kp: the fit never
#      sees them.
#   2. kern_lehrer --servo-aus-fit turns BAM's file into the servo profile kern/servos/NAME.json - the
#      whole servo, the fit inside.
#   3. kern_lehrer --messfahrt-pruefen holds the drives against the new servo. The verdict on the
#      drives held back is the proof: FITS there says the profile is the servo that was measured, on
#      drives the fit was not made from. (--validierung 0 fits on all 16 and proves nothing: a fit
#      reproduces the drives it was made from.)
# Then: "servo": "NAME" in the standing order (kern/tools/mag-auftrag.json), the profile committed
# with it, and mag trains on it.
#
# Needs python3 (with venv), git and the network for the first run; a kern_lehrer (--lehrer, or it is
# built here for the CPU). BAM and its packages go into the run's folder, nothing is installed elsewhere.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root="$(dirname "$here")"
repo="$(dirname "$root")"
fail() { echo "servo_fit: $*" >&2; exit 1; }
[ $# -ge 2 ] || fail "usage: kern/tools/servo_fit.sh LOGS NAME [--trials N] [--validierung P] [--lehrer kern_lehrer] [--out FILE]"
logs="$(cd "$1" 2>/dev/null && pwd)" || fail "no folder $1"
name="$2"; shift 2
trials=100000 held=8 lehrer="" out=""   # (100000 tries: BAM's default)
while [ $# -gt 0 ]; do
  [ $# -ge 2 ] || fail "$1 needs a value"
  case "$1" in
    --trials) trials="$2"; shift 2 ;;
    --validierung) held="$2"; shift 2 ;;
    --lehrer) lehrer="$2"; shift 2 ;;
    --out) out="$2"; shift 2 ;;
    *) fail "unknown option $1" ;;
  esac
done
[[ "$name" =~ ^[a-z0-9-]{1,32}$ ]] || fail "the servo's name is 1 to 32 lower-case letters, digits and '-'"
[[ "$trials" =~ ^[0-9]+$ ]] && [ "$trials" -ge 100 ] || fail "--trials: a number, 100 or more"
[[ "$held" =~ ^[0-9]+$ ]] || fail "--validierung: the P whose drives are held back (0: none)"
out="${out:-$root/servos/$name.json}"
. "$here/run_dir.sh"
work="$KERN_RUN_DIR/servo-fit"
rm -rf "$work/processed" "$work/fitted" "$work/held"
mkdir -p "$work/processed" "$work/fitted" "$work/held" "$(dirname "$out")"
# The drives by their P: those held back, and those the fit is made from.
count="$(python3 -I - "$logs" "$held" "$work/fitted" "$work/held" <<'PY'
import json, os, shutil, sys
logs, held, fitted, kept = sys.argv[1], int(sys.argv[2]), sys.argv[3], sys.argv[4]
n = [0, 0]
for name in sorted(os.listdir(logs)):
    if not name.endswith(".json"): continue
    back = held > 0 and json.load(open(os.path.join(logs, name)))["kp"] == held
    shutil.copy(os.path.join(logs, name), os.path.join(kept if back else fitted, name))
    n[back] += 1
print(n[0], n[1])
PY
)" || fail "the logs in $logs cannot be read (BAM's raw logs, as kern_robotd --messfahrt writes them)"
read -r count_fit count_held <<< "$count"
[ "$count_fit" -ge 1 ] || fail "no logs (*.json) in $logs"
[ "$held" = 0 ] || [ "$count_held" -ge 1 ] || fail "no drive with P $held in $logs to hold back (--validierung)"

# ---- BAM, at the commit the reference is pinned to, in an environment of its own
commit="$(python3 -I -c 'import json,sys; print(json.load(open(sys.argv[1]))["bam"]["commit"])' "$repo/tools/referenz/quelle.json")"
if [ ! -d "$work/bam/.git" ]; then
  mkdir -p "$work/bam"
  git -C "$work/bam" init -q
  git -C "$work/bam" remote add origin https://github.com/Rhoban/bam
  git -C "$work/bam" fetch -q --depth 1 origin "$commit"
  git -C "$work/bam" -c advice.detachedHead=false checkout -q FETCH_HEAD
fi
[ "$(git -C "$work/bam" rev-parse HEAD)" = "$commit" ] || fail "BAM is not at $commit"
python3 -m venv "$work/env"
# (bam/fit.py imports wandb whether it reports to it or not; WANDB_MODE=disabled keeps it silent)
"$work/env/bin/pip" install -q $(python3 -I -c 'import json,sys; q=json.load(open(sys.argv[1])); print("numpy=="+q["pakete"]["numpy"], *(k+"=="+v for k,v in q["pakete_fit"].items()))' "$repo/tools/referenz/quelle.json")
bam() { (cd "$work" && WANDB_MODE=disabled PYTHONPATH="$work/bam" "$work/env/bin/python" -m "$@"); }

echo "servo_fit: $count_fit drives of $logs to fit, $count_held held back (P $held); BAM ${commit:0:7}, $trials tries"
bam bam.process --raw "$logs" --logdir "$work/processed" --dt 0.005 > "$work/process.log" 2>&1 || { tail -5 "$work/process.log" >&2; fail "bam.process"; }
rm -f "$work/fit.json"
bam bam.fit --actuator sts3215 --model m6 --logdir "$work/processed" --output "$work/fit.json" --trials "$trials" --validation_kp "$held" \
  --set "{'max_velocity': 100.0}" > "$work/fit.log" 2>&1 ||
  { tail -5 "$work/fit.log" >&2; fail "bam.fit"; }
python3 -I -c 'import json,sys; d=json.load(open(sys.argv[1])); assert d.get("model")=="m6" and "kt" in d' "$work/fit.json" 2>/dev/null || fail "bam.fit wrote no fit ($work/fit.log)"
echo "servo_fit: BAM's score on the drives it fitted: $(grep -o 'Best score: [0-9.e-]*' "$work/fit.log" | tail -1 | cut -d' ' -f3) rad"

# ---- the servo profile, and the drives held against it
if [ -z "$lehrer" ]; then
  KERN_NATIVE="${KERN_NATIVE:-0}" "$here/lehrer.sh" "$work/lehrer" > "$work/lehrer.log" 2>&1 || { tail -5 "$work/lehrer.log" >&2; fail "building kern_lehrer"; }
  lehrer="$work/lehrer/kern_lehrer"
fi
"$lehrer" --servo-aus-fit "$work/fit.json" --name "$name" --out "$out" \
  --quelle "BAM m6 fit (Rhoban BAM ${commit:0:7}, $trials tries) of $count_fit measurement drives of one's own HD-1910 (kern_robotd --messfahrt), at 7.4 V"
judge() {   # judge FOLDER FILE: Kern's verdict on the drives of FOLDER against the new servo
  "$lehrer" --messfahrt-pruefen "$1" --profil "$out" > "$2" || true
  tail -3 "$2"
  grep -q '^verdict: FITS' "$2"
}
echo; echo "the drives the fit was made from:"
judge "$work/fitted" "$work/verdict-fitted.txt" || fail "the fit does not reproduce the drives it was made from: more --trials, or look at the drives (a loose arm, a wrong --masse or --laenge)"
if [ "$held" = 0 ]; then
  echo "servo_fit: $out is written - not proven: no drives were held back (--validierung 0)."
  exit 0
fi
echo; echo "the drives held back (P $held) - the fit never saw them:"
judge "$work/held" "$work/verdict-held.txt" || fail "the fit does not hold on the drives it never saw: it is not the servo yet - more --trials (BAM's default is 100000)"
echo "servo_fit: $out is the servo that was measured. Train on it: \"servo\": \"$name\" in kern/tools/mag-auftrag.json, the profile committed with it."
