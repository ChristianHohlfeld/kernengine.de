#!/usr/bin/env bash
# Bring the Lehrer's service on mag to the Studio's build (docs/lehrer-mag.md). It runs on mag, in the
# service's own checkout:
#   mag-lehrer-update.sh --auto      what mag's timer runs every few minutes (mag-lehrer-update.timer):
#                                    when the release on kernengine.de has another trainer, or other
#                                    files for mag, than what runs here and no training is running,
#                                    fetch it, build kern_lehrer if the trainer changed, install what
#                                    of it is root's (mag-root-install.sh, the one command sudoers lets
#                                    it run) and let the service start again. Never interrupts a training,
#                                    and a release that changes neither is left alone - whatever its
#                                    commit, and with a paused training too: its checkpoint stays one
#                                    this trainer continues.
#   mag-lehrer-update.sh             by hand, once on a new mag (sudo, with a password): the same, and it
#                                    installs root's files and the sudoers line that lets --auto do it
#                                    from then on, a reboot included. A running training is stopped and saved.
#   mag-lehrer-update.sh <commit>    by hand, that commit instead of the live build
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
sha="${1:-}"
out="$here/build-hip"
service_url="${KERN_LEHRER_URL:-http://127.0.0.1:8799}"
live_url="${KERN_STUDIO_BUILD_URL:-https://kernengine.de/editor/build.json}"
unit_dir="${KERN_LEHRER_UNIT_DIR:-/etc/systemd/system}"
lib_dir="${KERN_LEHRER_LIB_DIR:-/usr/local/lib/kern-lehrer}"
say() { echo "Kern Lehrer on mag: $*"; }
field() { python3 -c 'import json,sys; print(json.load(sys.stdin)[sys.argv[1]])' "$1" 2>/dev/null || true; }
ask() { curl -fsS --max-time 15 -H 'X-Kern-Lehrer: 1' "$service_url$1" 2>/dev/null || true; }
# The trainer the service answers with, and the service's own file as Git names it ("" when it does not answer).
running() { ask /v1/info | field "$1"; }
# The current job's state ("" when there is none or the service does not answer).
job_state() { ask /v1/current | field state; }
# Is a training running? (A paused one, a finished one, or none, is not.)
training() {
  local state
  state="$(job_state)"
  [ -n "$state" ] && [ "$state" != done ] && [ "$state" != stopped ] && [ "$state" != error ] && [ "$state" != paused ]
}
# Is one paused? It holds up only an update to another trainer: with the same one the service saves
# it when it starts again (as it does on stopping), and the Studio continues it ("Continue this
# training on mag"); with another its checkpoint could not be continued.
paused() { [ "$(job_state)" = paused ]; }
# The files that are installed as root's, as [file in the checkout, where it is installed].
root_files() {
  printf '%s %s\n' kern/tools/mag-exclusive.py "$lib_dir/mag-exclusive.py" \
    kern/tools/mag-root-install.sh "$lib_dir/mag-root-install.sh" \
    kern/tools/mag-lehrer.service "$unit_dir/mag-lehrer.service" \
    kern/tools/mag-lehrer-update.service "$unit_dir/mag-lehrer-update.service" \
    kern/tools/mag-lehrer-update.timer "$unit_dir/mag-lehrer-update.timer"
}
# Waits until the service answers as what is checked out here: this trainer, this service file.
wait_for_service() {
  local i
  for i in $(seq 1 30); do
    if [ "$(running build)" = "$trainer" ] && [ "$(running service)" = "$service" ]; then
      say "running ${sha:0:7}, trainer $trainer"; return 0
    fi
    sleep 1
  done
  say "the service does not answer as ${sha:0:7}, trainer $trainer (journalctl -u mag-lehrer.service)" >&2
  return 1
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
    exit 0
  fi
  if training; then say "release ${sha:0:7} is live; waiting for the running training to finish"; exit 0; fi
  if paused && [ "$live_trainer" != "$(running build)" ]; then
    say "release ${sha:0:7} is live with another trainer; waiting for the paused training to be continued or stopped"; exit 0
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
# A mag whose sudoers does not yet let this install them (set up before the installer existed):
# leave everything as it is, before anything is checked out.
if [ "$auto" = 1 ] && [ "$root_changed" = 1 ] && ! sudo -n -l "$lib_dir/mag-root-install.sh" >/dev/null 2>&1; then
  say "release ${sha:0:7} changes root's files, and sudo does not let this install them. Run once by hand: $here/kern/tools/mag-lehrer-update.sh" >&2
  exit 3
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
if [ -n "$live_trainer" ] && [ "$built" = "$live_trainer" ] && [ -x "$out/kern_lehrer" ]; then
  # The build here computes as the release does (whatever commit it was built from).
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
  if [ -n "$live_trainer" ] && [ "$live_trainer" != "$trainer" ]; then
    say "the release names trainer $live_trainer, the build here computes $trainer: mag stays as it is (kern_lehrer --kennung here and in the CI tell where they part)" >&2
    exit 1
  fi
  say "built trainer $trainer"
fi

if [ "$auto" = 1 ]; then
  # Root's files: installed by the root-owned installer, the one command sudoers allows here - never
  # under a running training (its GPU hook is in use).
  if [ "$root_changed" = 1 ]; then
    if training; then say "release ${sha:0:7} is ready; waiting for the running training to finish"; exit 0; fi
    if ! sudo -n "$lib_dir/mag-root-install.sh" "$here" "$sha"; then
      say "release ${sha:0:7} changes root's files, and sudo does not let this install them. Run once by hand: $here/kern/tools/mag-lehrer-update.sh" >&2
      exit 3
    fi
    say "installed root's files of ${sha:0:7}"
  fi
  if [ "$root_changed" = 0 ] && [ "$(running build)" = "$trainer" ] && [ "$(running service)" = "$service" ]; then
    say "release ${sha:0:7} is checked out; the service runs as it is"   # (only scripts changed)
    exit 0
  fi
  # A training that began while this was building keeps the service it began with; the next run of
  # the timer finds the build ready and only has to do this step.
  if training; then say "release ${sha:0:7} is ready; waiting for the running training to finish"; exit 0; fi
  if paused; then
    if [ "$(running build)" != "$trainer" ]; then
      say "release ${sha:0:7} is ready with another trainer; waiting for the paused training to be continued or stopped"; exit 0
    fi
    say "the paused training is saved as the service starts again; the same trainer continues it"
  fi
  # The service is this user's process: asked to end, it ends, and systemd starts it again
  # (Restart=always) with the checkout and the build that are here now.
  pid="${KERN_LEHRER_PID:-$(systemctl show -p MainPID --value mag-lehrer.service 2>/dev/null || true)}"
  if [ -n "$pid" ] && [ "$pid" != 0 ]; then kill -TERM "$pid" 2>/dev/null || true; fi
  wait_for_service
  exit
fi

say "installing root's files (the service, the GPU hook, the timer, the installer, sudoers) and restarting the service (sudo)"
sudo "$here/kern/tools/mag-root-install.sh" "$here" "$sha"
sudo "${KERN_LEHRER_SYSTEMCTL:-systemctl}" restart mag-lehrer.service
wait_for_service
