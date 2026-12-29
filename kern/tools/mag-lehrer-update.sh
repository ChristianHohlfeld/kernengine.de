#!/usr/bin/env bash
# Bring the Lehrer's service on mag to the Studio's build (docs/lehrer-mag.md). It runs on mag, in the
# service's own checkout:
#   mag-lehrer-update.sh --auto      what mag's timer runs every few minutes (mag-lehrer-update.timer):
#                                    when the release on kernengine.de has another trainer, or other
#                                    files for mag, than what runs here: fetch it, build kern_lehrer if
#                                    the trainer changed, install what of it is root's
#                                    (mag-root-install.sh, the one command sudoers lets it run) and let
#                                    the service start again. While the standing order's training is under
#                                    way it waits; another training that runs or is paused is saved
#                                    (stopped) as the service ends. A release that changes neither is left alone,
#                                    whatever its commit.
#   mag-lehrer-update.sh             by hand, once on a new mag (sudo, with a password): the same, and it
#                                    installs root's files and the sudoers line that lets --auto do it
#                                    from then on, a reboot included.
#   mag-lehrer-update.sh <commit>    by hand, that commit instead of the live build
# Each run that leaves the service as the checkout's then gives it the checkout's standing order
# (kern/tools/mag-auftrag.json, docs/lehrer-mag.md): a training mag starts by itself, once for each
# trainer - when no training runs or waits; one that ended is not started again.
# The Studio and the service only talk to each other when they have the same trainer (its id:
# trainer_id.sh, over what the build computes - not which commit it is of). The CI names the
# release's in build.json; the build here names its own in build-hip/BUILD (trainer_id.sh over the
# kern_lehrer it built), and the service says it from there. The two must be the same: a build here
# that computes otherwise than the CI's is a fault, said loudly, and the service is left as it is.
set -euo pipefail
here="$(cd "$(dirname "$0")/../.." && pwd)"
cd "$here"
auto=0
if [ "${1:-}" = "--auto" ]; then auto=1; shift; fi
# As it ends, mag reports how it trains (branch mag/bericht; at most every ten minutes).
if [ "$auto" = 1 ]; then trap '"$here/kern/tools/mag-bericht.sh" "$here" >/dev/null || true' EXIT; fi
sha="${1:-}"
out="$here/build-hip"
service_url="${KERN_LEHRER_URL:-http://127.0.0.1:8799}"
live_url="${KERN_STUDIO_BUILD_URL:-https://kernengine.de/editor/build.json}"
unit_dir="${KERN_LEHRER_UNIT_DIR:-/etc/systemd/system}"
lib_dir="${KERN_LEHRER_LIB_DIR:-/usr/local/lib/kern-lehrer}"
# What it says goes to the journal, and into build-hip/update.log for mag's report (mag-bericht.sh).
say() {
  echo "Kern Lehrer on mag: $*"
  { mkdir -p "$out" && printf '%s %s\n' "$(date -u '+%Y-%m-%d %H:%M')" "$*" >> "$out/update.log"; } 2>/dev/null || true
}
field() { python3 -c 'import json,sys; print(json.load(sys.stdin)[sys.argv[1]])' "$1" 2>/dev/null || true; }
ask() { curl -fsS --max-time 15 -H 'X-Kern-Lehrer: 1' "$service_url$1" 2>/dev/null || true; }
# The trainer the service answers with, and the service's own file as Git names it ("" when it does not answer).
running() { ask /v1/info | field "$1"; }
# The current job's state ("" when there is none or the service does not answer).
job_state() { ask /v1/current | field state; }
# Is a training under way - waiting for the GPU, checking it, running, paused or ending? (The service
# saves it as it ends, and goes on with it as it starts again if its trainer stays the same.)
training() { case "$(job_state)" in running|paused|waiting|checking|stopping) return 0;; *) return 1;; esac; }
# The files that are installed as root's, as [file in the checkout, where it is installed].
root_files() {
  printf '%s %s\n' kern/tools/mag-exclusive.py "$lib_dir/mag-exclusive.py" \
    kern/tools/mag-root-install.sh "$lib_dir/mag-root-install.sh" \
    kern/tools/mag-lehrer.service "$unit_dir/mag-lehrer.service" \
    kern/tools/mag-lehrer-update.service "$unit_dir/mag-lehrer-update.service" \
    kern/tools/mag-lehrer-update.timer "$unit_dir/mag-lehrer-update.timer" \
    kern/tools/mag-gesund.sh "$lib_dir/mag-gesund.sh" \
    kern/tools/mag-schutz/lehrer.slice "$unit_dir/lehrer.slice" \
    kern/tools/mag-schutz/mag-oom-schutz.service "$unit_dir/mag-oom-schutz.service" \
    kern/tools/mag-schutz/mag-oom-schutz.timer "$unit_dir/mag-oom-schutz.timer" \
    kern/tools/mag-schutz/mag-oom-schutz.sh "$lib_dir/schutz/mag-oom-schutz.sh" \
    kern/tools/mag-schutz/mag-rtnl-wacht.service "$unit_dir/mag-rtnl-wacht.service" \
    kern/tools/mag-schutz/mag-rtnl-wacht.timer "$unit_dir/mag-rtnl-wacht.timer" \
    kern/tools/mag-schutz/mag-rtnl-wacht.sh "$lib_dir/schutz/mag-rtnl-wacht.sh" \
    kern/tools/mag-schutz/oom-schutz.conf "$lib_dir/schutz/oom-schutz.conf" \
    kern/tools/mag-schutz/sshd-mag-schutz.conf "$lib_dir/schutz/sshd-mag-schutz.conf" \
    kern/tools/mag-schutz/earlyoom.default "$lib_dir/schutz/earlyoom.default" \
    kern/tools/mag-schutz/wext-guard/mag_wext_guard.c "$lib_dir/schutz/wext-guard/mag_wext_guard.c" \
    kern/tools/mag-schutz/wext-guard/Makefile "$lib_dir/schutz/wext-guard/Makefile" \
    kern/tools/mag-schutz/wext-guard/dkms.conf "$lib_dir/schutz/wext-guard/dkms.conf"
}
# Waits until the service answers as what is checked out here: this trainer, this service file - as
# long as systemd gives a service to end (TimeoutStopSec=360: it saves a training first), and its start.
wait_for_service() {
  local i
  for i in $(seq 1 400); do
    if [ "$(running build)" = "$trainer" ] && [ "$(running service)" = "$service" ] && [ "$(running program)" = "$program" ]; then
      say "running ${sha:0:7}, trainer $trainer"; return 0
    fi
    sleep 1
  done
  say "the service does not answer as ${sha:0:7}, trainer $trainer (journalctl -u mag-lehrer.service)" >&2
  return 1
}
# The standing order: once for each order and trainer (the key in build-hip/.auftrag), given to the
# service when it has no training that runs or waits. Its job id is the key's (uuid5): asked twice,
# the service answers with the same job.
# An order given anew - its robot's numbers changed (the weight, weighed), or the trainer computes
# otherwise - does not begin from nothing: its training goes on from the earlier orders' trainings
# (their jobs: the keys in build-hip/.auftrag), the one of its task and servos that got furthest
# (the service picks it, lehrer_remote.py carry_from; kern_lehrer --weiter-von). The order says
# otherwise with "goOnFrom": false (from nothing - when the model demands it: another observation,
# action or network; the trainer finds that out by itself too) or a job's id (from that one).
# What makes a stage of the standing order this stage (its note), one line for each stage, in order.
# The order is one training (the file is the stage, its note the file's hash, as ever) or a sequence
# of them ("stufen": [...]; the note of each is the hash of that stage alone, so a stage put behind
# it or changed beside it leaves it the stage it was). A stage that trains on one's own servo
# ("servo": a name with a profile kern/servos/<name>.json, made by kern/tools/servo_fit.sh from the
# measurement drives) has that profile in its note: the servo measured anew is another stage. Of the
# checkout, or of a commit ($1). Nothing: no standing order there.
stages() {
  local file=kern/tools/mag-auftrag.json commit="${1:-}" blob="" text="" servo json profile
  local lines='import json, re, sys
try: order = json.load(sys.stdin)
except Exception: sys.exit(0)
if not isinstance(order, dict): sys.exit(0)
many = isinstance(order.get("stufen"), list)
for stage in (order["stufen"] if many else [order]):
    if not isinstance(stage, dict): continue
    servo = stage.get("servo")
    servo = servo if isinstance(servo, str) and re.fullmatch(r"[a-z0-9-]{1,32}", servo) else ""
    print(servo + "|" + (json.dumps(stage, sort_keys=True, separators=(",", ":"), ensure_ascii=True) if many else "-"))'
  if [ -n "$commit" ]; then
    blob="$(git -C "$here" rev-parse --verify --quiet "$commit:$file" 2>/dev/null || true)"
    [ -n "$blob" ] || return 0
    text="$(git -C "$here" cat-file blob "$blob" 2>/dev/null)" || return 0
  else
    [ -f "$here/$file" ] || return 0
    blob="$(git -C "$here" hash-object "$here/$file")"
    text="$(cat "$here/$file")"
  fi
  printf '%s' "$text" | python3 -c "$lines" 2>/dev/null | while IFS='|' read -r servo json; do
    profile=""
    if [ -n "$servo" ]; then
      if [ -n "$commit" ]; then profile="$(git -C "$here" rev-parse --verify --quiet "$commit:kern/servos/$servo.json" 2>/dev/null || true)"
      elif [ -f "$here/kern/servos/$servo.json" ]; then profile="$(git -C "$here" hash-object "$here/kern/servos/$servo.json")"; fi
    fi
    # (one training: the file's own hash - the key it always had)
    if [ "$json" = "-" ]; then json="$blob"; else json="$(printf '%s\n' "$json" | git hash-object --stdin)"; fi
    if [ -n "$profile" ]; then printf '%s %s\n' "$json" "$profile" | git hash-object --stdin; else printf '%s\n' "$json"; fi
  done
}
# Has a training of this stage ($1: its note) ended by its checks - under any trainer it was given
# with (the keys in build-hip/.auftrag; mag-bericht.sh writes "... ended: the last N networks passed"
# into build-hip/netz-pruefung.log when it ends one)? Its network passed and is kept
# (build-hip/bestanden/, netz/<task>-<servo>-bestanden): the stage is done.
passed() {
  python3 - "$1" "$out/.auftrag" "$out/netz-pruefung.log" <<'PY' 2>/dev/null
import re, sys, uuid
note = sys.argv[1]
try:
    keys = [line.strip() for line in open(sys.argv[2]) if line.strip()]
    log = open(sys.argv[3], errors="replace").read()
except OSError:
    sys.exit(1)
for key in keys:
    if not key.startswith(note + " "): continue
    job = str(uuid.uuid5(uuid.NAMESPACE_URL, "kern-lehrer-auftrag " + key))
    if re.search(r" netz/[a-z_]+-" + re.escape(job[:8]) + r"-\d+ ended: ", log): sys.exit(0)
sys.exit(1)
PY
}
# The stages are trained one after the other, each once for its note and the trainer (the key in
# build-hip/.auftrag): the first that has not been given yet is given when no training runs or waits.
# A stage whose training ended by its checks is done for every later trainer too: a release that
# computes otherwise does not train a passed network again (17.12.2026: it did, and stopped the stage
# after it). To train it again, change the stage - that gives it a new note.
order() {
  local file="$here/kern/tools/mag-auftrag.json" build workers key="" body answer origin note n=0 next=""
  [ -f "$file" ] || return 0
  build="$(running build)"; workers="$(running workers)"
  [ -n "$build" ] && [ -n "$workers" ] || return 0
  while IFS= read -r note; do
    key="$note $build"
    if grep -qxF "$key" "$out/.auftrag" 2>/dev/null || passed "$note"; then n=$((n + 1)); continue; fi
    next=1
    break
  done < <(stages)
  [ -n "$next" ] || return 0
  if training; then return 0; fi
  # Nothing starts that departs from Pollen's recipe or from the robot that was weighed unless the stage says who
  # agreed to it (Chris, 29.12.2026: four trainings had run on a duck that does not exist).
  local held=""
  if ! held="$(python3 -I "$here/kern/tools/pollen_pruefen.py" --auftrag "$file" --servos "$here/kern/servos" --stufe "$n" 2>&1)"; then
    say "the standing order is not started: ${held:-kern/tools/pollen_pruefen.py failed}" >&2; return 0
  fi
  if ! body="$(python3 - "$file" "$key" "$build" "$workers" "$out/.auftrag" "$n" <<'PY'
import json, sys, uuid
order = json.load(open(sys.argv[1]))
if isinstance(order.get("stufen"), list):
    order = [stage for stage in order["stufen"] if isinstance(stage, dict)][int(sys.argv[6])]
workers = int(sys.argv[4])
job_of = lambda key: str(uuid.uuid5(uuid.NAMESPACE_URL, "kern-lehrer-auftrag " + key))
job = {"id": job_of(sys.argv[2]), "build": sys.argv[3],
       "task": order["task"], "iterations": order["iterations"], "envs": max(1, order["envsTotal"] // workers),
       "envsTotal": order["envsTotal"], "seed": order["seed"]}
# What its training goes on from: the earlier orders' jobs (the newest 32), unless the order says.
origin = order.get("goOnFrom")
if origin is None:
    try:
        keys = [line.strip() for line in open(sys.argv[5]) if line.strip()]
    except OSError:
        keys = []
    origin = [job_of(key) for key in keys[-32:] if key != sys.argv[2]]
if origin:
    job["goOnFrom"] = origin
if "servo" in order:
    job["servo"] = order["servo"]   # the robot's servos (kern_lehrer --profil)
if "robotMass" in order:
    job["robotMass"] = order["robotMass"]   # the built robot's weight, weighed, kg (kern_lehrer --masse)
if "robotToes" in order:
    job["robotToes"] = order["robotToes"]   # ... and what of it stands on the front ends of its soles, kg (--zehen)
if "robotHead" in order:
    job["robotHead"] = order["robotHead"]   # ... and what of it the head is, kg (--kopf)
for key in ("robotHeadForward", "robotHeadUp"):
    if key in order:
        job[key] = order[key]               # ... and where its centre of mass sits, m (--kopf-vor, --kopf-hoch)
if "endAfterPasses" in order:
    job["endAfterPasses"] = order["endAfterPasses"]   # it ends after so many passed networks in a row (mag-bericht.sh)
if "endNotBefore" in order:
    job["endNotBefore"] = order["endNotBefore"]       # ... counted from this round on (the recipe's curricula are through)
if "initStd" in order:
    job["initStd"] = order["initStd"]                 # the action noise it begins with (kern_lehrer --init-std)
if "startFrom" in order:
    job["startFrom"] = order["startFrom"]             # the network it begins as (lehrer_remote.py: Pollen's alpha_stand)
if "curriculumFrom" in order:
    job["curriculumFrom"] = order["curriculumFrom"]   # where its curricula stand as it begins (kern_lehrer --lehrplan-ab)
if "cleanShare" in order:
    job["cleanShare"] = order["cleanShare"]           # the share of its episodes on the clean robot (--sauber-anteil)
print(json.dumps({"job": job, "name": order["name"]}))
PY
  )"; then
    say "the standing order kern/tools/mag-auftrag.json cannot be read" >&2; return 0
  fi
  local name
  name="$(printf '%s' "$body" | python3 -c 'import json,sys; print(json.load(sys.stdin)["name"])' 2>/dev/null || true)"
  body="$(printf '%s' "$body" | python3 -c 'import json,sys; print(json.dumps(json.load(sys.stdin)["job"]))' 2>/dev/null || true)"
  # (its answer either way: the job, or why it was refused - {"error": ...}, said in the log below)
  local code="" start=""
  answer="$(curl -sS --max-time 30 -w '\n%{http_code}' -H 'X-Kern-Lehrer: 1' -H 'Content-Type: application/json' --data "$body" "$service_url/v1/jobs" 2>/dev/null)" || answer=""
  code="${answer##*$'\n'}"; answer="${answer%$'\n'*}"
  if [ "$code" = 200 ]; then
    printf '%s\n' "$key" >> "$out/.auftrag"
    # (said without the candidates: what it goes on from is one job, or nothing)
    body="$(printf '%s' "$body" | python3 -c 'import json,sys; j=json.load(sys.stdin); j.pop("goOnFrom", None); print(json.dumps(j))' 2>/dev/null || printf '%s' "$body")"
    origin="$(printf '%s' "$answer" | python3 -c 'import json,sys; print(json.load(sys.stdin)["config"].get("goOnFrom") or "")' 2>/dev/null || true)"
    say "started the standing order: $name ($body)"
    start="$(printf '%s' "$answer" | python3 -c 'import json,sys; print(json.load(sys.stdin)["config"].get("startFrom") or "")' 2>/dev/null || true)"
    if [ -n "$origin" ]; then say "it goes on from the training $origin (its learner, on the order's robot)"
    elif [ -n "$start" ]; then say "it begins as the network $start (startFrom)"
    else say "it begins from nothing (no earlier training of its task and servos to go on from)"; fi
  else
    local why
    why="$(printf '%s' "$answer" | python3 -c 'import json,sys; print(str(json.load(sys.stdin)["error"])[:500])' 2>/dev/null || true)"
    say "the service did not take the standing order: ${why:-no answer${code:+ (HTTP $code)}} ($body)" >&2
  fi
}
# The note of the checkout's stage whose training is under way (running, paused, waiting, checking,
# ending - or ended by the service, to go on): its job is the stage's for the trainer that runs.
# Nothing: none of the standing order's trainings is under way.
under_way() {
  local build
  build="$(running build)"
  [ -n "$build" ] || return 0
  stages | python3 -c '
import json, sys, uuid
try: job = json.loads(sys.argv[2])
except Exception: sys.exit(0)
if not (job.get("state") in ("running", "paused", "waiting", "checking", "stopping") or (job.get("state") == "stopped" and job.get("interrupted") is True)): sys.exit(0)
for note in sys.stdin.read().split("\n"):
    if note and job.get("id") == str(uuid.uuid5(uuid.NAMESPACE_URL, "kern-lehrer-auftrag " + note + " " + sys.argv[1])):
        print(note)
        break' "$build" "$(ask /v1/current)" 2>/dev/null || true
}
ordering() { [ -n "$(under_way)" ]; }
# Does the release ($sha) end the training under way on purpose? Its standing order then names that training
# ("replaces": the first eight characters or more of the job's id) - so it does it once, to that one. Unsure (no
# fetch, no such commit): no - the release waits.
replaces_it() {
  git -C "$here" fetch --quiet origin 2>/dev/null || return 1
  git -C "$here" cat-file -e "$sha^{commit}" 2>/dev/null || return 1
  git -C "$here" show "$sha:kern/tools/mag-auftrag.json" 2>/dev/null | python3 -c '
import json, sys
try:
    named = json.load(sys.stdin).get("replaces")
    job = json.loads(sys.argv[1]).get("id") or ""
except Exception:
    sys.exit(1)
sys.exit(0 if isinstance(named, str) and len(named) >= 8 and job.startswith(named) else 1)' "$(ask /v1/current)" 2>/dev/null
}
self="$(git hash-object "$0")"
args=("$@")

live_trainer="" live_mag=""
if [ -z "$sha" ]; then
  live="$(curl -fsS --max-time 15 "$live_url" 2>/dev/null || true)"
  sha="$(printf '%s' "$live" | field sha)"
  live_trainer="$(printf '%s' "$live" | field trainer)"
  live_mag="$(printf '%s' "$live" | field mag)"
  if ! [[ "$sha" =~ ^[a-f0-9]{40}$ ]]; then
    say "the live build could not be read from $live_url" >&2
    if [ "$auto" = 1 ]; then exit 0; fi   # (the timer tries again)
    exit 1
  fi
fi
if [ "$auto" = 1 ]; then
  # The release names its trainer and its files for mag. Both as they are here, and the service
  # running as the checkout's: nothing to do, and nothing is fetched.
  if [ -n "$live_trainer" ] && [ "$live_trainer" = "$(running build)" ] && [ "$live_trainer" = "$(cat "$out/BUILD" 2>/dev/null || true)" ] &&
     [ "$live_mag" = "$(kern/tools/trainer_id.sh --mag)" ] && [ "$(running service)" = "$(git rev-parse HEAD:kern/tools/lehrer_remote.py)" ]; then
    order
    exit 0
  fi
  # While the standing order's training is under way, every release waits until it has ended: one that computes otherwise
  # would start it again from nothing, one that does not would interrupt it, one that changes its stage or its robot would
  # drop what it has learned (27.12.2026: two trainings were lost to releases in one morning; Chris: it is to run through).
  # Only a release whose order names that very training ("replaces") ends it. Another training (the Studio's) holds nothing up.
  if ordering && ! replaces_it; then
    say "release ${sha:0:7} waits while the standing order's training is under way"
    exit 0
  fi
fi
# One update at a time (the timer's and one by hand never build into the same directory together).
exec 9>"$here/.git/mag-lehrer-update.lock"
if ! flock -n 9; then
  say "another update is running"
  if [ "$auto" = 1 ]; then exit 0; fi
  exit 1
fi
git fetch --quiet origin
# Does the release change a file of root's? (--auto installs it with mag-root-install.sh.)
root_changed=0
while read -r file installed; do
  if ! git show "$sha:$file" 2>/dev/null | cmp -s - "$installed"; then root_changed=1; fi
done < <(root_files)
# A mag whose sudoers does not let this install them is not set up (mag-lehrer-update.sh by hand,
# once): an error, said before anything is checked out.
if [ "$auto" = 1 ] && [ "$root_changed" = 1 ] && ! sudo -n -l "$lib_dir/mag-root-install.sh" >/dev/null 2>&1; then
  say "mag is not set up: sudo does not let this run $lib_dir/mag-root-install.sh (set it up once: $here/kern/tools/mag-lehrer-update.sh)" >&2
  exit 1
fi
git checkout --quiet --detach "$sha"
sha="$(git rev-parse HEAD)"
# The release may have brought a newer one of this very script: that one goes on from here.
if [ "$(git hash-object "$0")" != "$self" ]; then
  if [ "$auto" = 1 ]; then exec "$0" --auto "$sha"; fi
  exec "$0" "$sha"
fi
service="$(git rev-parse HEAD:kern/tools/lehrer_remote.py)"

built="$(cat "$out/BUILD" 2>/dev/null || true)"
# The trainer's sources (trainer_id.sh --quelle): a release can compute the same (the same trainer's
# id) and still be another program - faster, say. It is built; the build is incremental.
quelle="$(kern/tools/trainer_id.sh --quelle)"
if [ -n "$live_trainer" ] && [ "$built" = "$live_trainer" ] && [ -x "$out/kern_lehrer" ] && [ "$(cat "$out/QUELLE" 2>/dev/null || true)" = "$quelle" ]; then
  # The build here computes as the release does, from its sources.
  trainer="$built"
  say "trainer $trainer is built already"
else
  hip="${KERN_LEHRER_HIP:-1}"
  if [ "$hip" = 1 ]; then
    # ROCm's compiler: HIPCC if set, else the one the last build here used (build-hip/.hipcc), else the
    # one on PATH, else the newest /opt/rocm*/bin/hipcc. A shell on mag does not have ROCm on its PATH:
    # name the compiler once (HIPCC=/path/to/hipcc), and every later run finds it by itself.
    remember="$out/.hipcc"
    hipcc="${HIPCC:-}"
    if [ -z "$hipcc" ] && [ -f "$remember" ]; then hipcc="$(cat "$remember")"; fi
    if [ -z "$hipcc" ]; then hipcc="$(command -v hipcc || true)"; fi
    if [ -z "$hipcc" ]; then hipcc="$({ ls -d /opt/rocm*/bin/hipcc 2>/dev/null || true; } | sort -V | tail -1)"; fi
    if [ -z "$hipcc" ] || ! command -v "$hipcc" >/dev/null; then
      say "no hipcc found (HIPCC, $remember, PATH, /opt/rocm*/bin). Run again with HIPCC=/path/to/hipcc" >&2; exit 2
    fi
    # A ROCm unpacked somewhere of its own (on mag: under the home directory) is found by its tools
    # only when they are told where it is; a ROCm of the system needs none of this.
    rocm="$(cd "$(dirname "$hipcc")/.." && pwd)"
    if ls "$rocm"/lib/libamdhip64.so* >/dev/null 2>&1; then
      export ROCM_PATH="${ROCM_PATH:-$rocm}" HIP_PATH="${HIP_PATH:-$rocm}"
      export PATH="$rocm/bin:$PATH" LD_LIBRARY_PATH="$rocm/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
    fi
    export HIPCC="$hipcc"
    say "building ${sha:0:7} with $hipcc"
  else
    say "building ${sha:0:7} (CPU)"
  fi
  # From here until BUILD is written the directory holds no build that could be named.
  rm -f "$out/BUILD"
  KERN_LEHRER_HIP="$hip" KERN_HIP_ARCH="${KERN_HIP_ARCH:-gfx906}" kern/tools/lehrer.sh "$out"
  if [ "$hip" = 1 ]; then printf '%s\n' "$hipcc" > "$out/.hipcc"; fi
  # What it computes: its behaviour probe and its learner (kern_lehrer --kennung), as the CI reckons it.
  if ! trainer="$(kern/tools/trainer_id.sh "$out/kern_lehrer")"; then
    say "the build of ${sha:0:7} gives no trainer's id (its probe, above)" >&2; exit 1
  fi
  printf '%s\n' "$trainer" > "$out/BUILD"
  printf '%s\n' "$quelle" > "$out/QUELLE"
  if [ -n "$live_trainer" ] && [ "$live_trainer" != "$trainer" ]; then
    say "the release names trainer $live_trainer, the build here computes $trainer: mag stays as it is (kern_lehrer --kennung here and in the CI tell where they part)" >&2
    exit 1
  fi
  say "built trainer $trainer"
fi
# The program the service is to run (its /v1/info names the one it runs).
program="$(git hash-object "$out/kern_lehrer")"

if [ "$auto" = 1 ]; then
  # Root's files: installed by the root-owned installer, the one command sudoers allows here.
  if [ "$root_changed" = 1 ]; then
    sudo -n "$lib_dir/mag-root-install.sh" "$here" "$sha"
    say "installed root's files of ${sha:0:7}"
  fi
  if [ "$root_changed" = 0 ] && [ "$(running build)" = "$trainer" ] && [ "$(running service)" = "$service" ] && [ "$(running program)" = "$program" ]; then
    say "release ${sha:0:7} is checked out; the service runs as it is"   # (only scripts changed)
    order
    exit 0
  fi
  if training; then
    if [ "$(running build)" = "$trainer" ]; then say "the training on mag is saved as the service starts again, and goes on"
    else say "the training on mag is saved as the service starts again; the new trainer computes differently: it does not go on"; fi
  fi
  # The service is this user's process: asked to end, it ends, and systemd starts it again
  # (Restart=always) with the checkout and the build that are here now.
  pid="${KERN_LEHRER_PID:-$(systemctl show -p MainPID --value mag-lehrer.service 2>/dev/null || true)}"
  if [ -n "$pid" ] && [ "$pid" != 0 ]; then kill -TERM "$pid" 2>/dev/null || true; fi
  wait_for_service
  order
  exit
fi

say "installing root's files (the service, the GPU hook, the timer, the installer, sudoers) and restarting the service (sudo)"
sudo "$here/kern/tools/mag-root-install.sh" "$here" "$sha"
sudo "${KERN_LEHRER_SYSTEMCTL:-systemctl}" restart mag-lehrer.service
wait_for_service
order
