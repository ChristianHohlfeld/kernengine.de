#!/usr/bin/env bash
# mag follows the Studio's build by itself (kern/tools/mag-lehrer-update.sh --auto, docs/lehrer-mag.md).
# The whole of it without mag: a checkout of its own at this commit, the real service
# (lehrer_remote.py --build-file) kept running the way systemd keeps it (started again when it
# ends), a "live" build.json, and real builds of kern_lehrer (CPU) - the trainer's id is what a
# build computes (trainer_id.sh, kern_lehrer --kennung), so every id here comes from a build. Run
# from the repository:
#   kern/tests/mag_update_test.sh [work-dir]
set -euo pipefail
repo="$(cd "$(dirname "$0")/../.." && pwd)"
work="${1:-$(mktemp -d)}"
mkdir -p "$work"
work="$(cd "$work" && pwd)"
port=18799 live_port=18800 busy_port=18801 paused_port=18802 order_port=18803 netz_port=18805 servo_port=18806 stage_port=18807   # (14b uses order_port + 1)
fail() { echo "FAILED: $*" >&2; exit 1; }
pids=()
cleanup() {
  touch "$work/stop"
  # (KILL: the mocks answer TERM as the real service does - they go on, "stopped" - and would
  # otherwise outlive the test on its ports)
  for p in "${pids[@]}" $(cat "$work/service.pid" 2>/dev/null || true); do kill -KILL "$p" 2>/dev/null || true; done
}
trap cleanup EXIT

# "GitHub": this commit X and seven releases after it - D changes a document, S the service's file,
# R a source of the trainer without changing what it computes (a renamed variable), P one that
# computes the same but is another program (a function more), Z what the trainer computes (a
# reward's weight), U the update's own script, O a standing order.
git clone --quiet --no-hardlinks "$repo" "$work/origin"
og() { git -C "$work/origin" -c user.name=test -c user.email=test@example.com "$@"; }
release() { og add -A; og commit --quiet -m "$1"; og rev-parse HEAD; }
# (X without the repository's standing order: case 13 gives mag one of its own)
rm -f "$work/origin/kern/tools/mag-auftrag.json"
# (a commit of its own even when the repository has no standing order to take out)
og add -A; og commit --quiet --allow-empty -m "no standing order"; x="$(og rev-parse HEAD)"
echo "a note" > "$work/origin/kern/docs/a-note.md";                           d="$(release "a document")"
echo "# a remark" >> "$work/origin/kern/tools/lehrer_remote.py";              s="$(release "the service")"
tasks="$work/origin/kern/src/lehrer/tasks.cpp"
grep -q 'const f32 ph = phase(t.step), dz = p.position.z - z0_, up = upright(p);' "$tasks" || fail "R: the line to rename is not there"
sed -i 's/const f32 ph = phase(t.step), dz = p.position.z - z0_, up = upright(p);/const f32 phase_now = phase(t.step), dz = p.position.z - z0_, up = upright(p);\n    const f32 ph = phase_now;  \/\/ (renamed)/' "$tasks"
r="$(release "the trainer, the same")"
printf '\n// (another program, the same computation)\nint kern_test_marker_p() { return 7; }\n' >> "$tasks"
p="$(release "the trainer, the same, another program")"
grep -q 'r.add("upright", 2, upright(p));' "$tasks" || fail "Z: the line to change is not there"
sed -i 's/r.add("upright", 2, upright(p));/r.add("upright", 2.5f, upright(p));/' "$tasks"
z="$(release "the trainer, another")"
grep -q '^  echo "Kern Lehrer on mag: \$\*"$' "$work/origin/kern/tools/mag-lehrer-update.sh" || fail "U: the line to change is not there"
sed -i 's/^  echo "Kern Lehrer on mag: \$\*"$/  echo "Kern Lehrer on mag (newer script): $*"/' "$work/origin/kern/tools/mag-lehrer-update.sh"
u="$(release "the update itself")"
printf '%s\n' '{"name": "a test order", "task": "stand", "iterations": 1, "envsTotal": 2, "seed": 3}' > "$work/origin/kern/tools/mag-auftrag.json"
o="$(release "a standing order")"
# (the order as two stages, O2; W goes on from O's order, one training)
printf '%s\n' '{"stufen": [{"name": "stage one", "task": "stand", "iterations": 1, "envsTotal": 2, "seed": 4}, {"name": "stage two", "task": "stand", "iterations": 1, "envsTotal": 2, "seed": 5}]}' > "$work/origin/kern/tools/mag-auftrag.json"
o2="$(release "the standing order as two stages")"
# (K: an order the service refuses - the one network of servos without a walking network that passed mag's check)
printf '%s\n' '{"name": "a refused order", "task": "velstand", "servo": "xl330", "iterations": 1, "envsTotal": 2, "seed": 7, "goOnFrom": false, "abweichung": {"iterations": "a test", "envsTotal": "a test"}}' > "$work/origin/kern/tools/mag-auftrag.json"
k="$(release "a standing order the service refuses")"
# (K2: a stage that begins as Pollen's alpha_stand)
printf '%s\n' '{"name": "a stand-up order from a network", "task": "standup", "iterations": 1, "envsTotal": 2, "seed": 8, "goOnFrom": false, "startFrom": "alpha_stand", "initStd": 0.2, "abweichung": {"iterations": "a test", "envsTotal": "a test", "startFrom": "a test", "initStd": "a test"}}' > "$work/origin/kern/tools/mag-auftrag.json"
k2="$(release "a standing order that begins as a network")"
# (K3: a stage that departs from Pollen's recipe and says of nobody who agreed: kern/tools/pollen_pruefen.py)
printf '%s\n' '{"name": "a walking order that departs", "task": "velocity", "iterations": 50000, "envsTotal": 4096, "seed": 9, "goOnFrom": false, "startFrom": "alpha_stand"}' > "$work/origin/kern/tools/mag-auftrag.json"
k3="$(release "a standing order that departs from Pollen's recipe")"
printf '%s\n' '{"name": "a test order", "task": "stand", "iterations": 1, "envsTotal": 2, "seed": 3}' > "$work/origin/kern/tools/mag-auftrag.json"
sed -i 's/r.add("upright", 2.5f, upright(p));/r.add("upright", 3.0f, upright(p));/' "$tasks"
w="$(release "the trainer, another again; the same standing order")"
sed -i 's/r.add("upright", 3.0f, upright(p));/r.add("upright", 3.5f, upright(p));/' "$tasks"
printf '%s\n' '{"name": "a test order", "task": "stand", "iterations": 1, "envsTotal": 2, "seed": 3, "note": "the physics fixed"}' > "$work/origin/kern/tools/mag-auftrag.json"
n="$(release "the trainer, another, and the standing order renewed")"
# (the order on one's own servo, kern/servos: E; F another trainer with the same order and servo; G the servo measured anew)
mkdir -p "$work/origin/kern/servos"
printf '%s\n' '{"name": "hd1910-test", "measured": 1}' > "$work/origin/kern/servos/hd1910-test.json"
printf '%s\n' '{"name": "a test order", "task": "stand", "iterations": 1, "envsTotal": 2, "seed": 3, "servo": "hd1910-test"}' > "$work/origin/kern/tools/mag-auftrag.json"
e="$(release "the standing order on one's own servo")"
sed -i 's/r.add("upright", 3.5f, upright(p));/r.add("upright", 4.0f, upright(p));/' "$tasks"
f="$(release "the trainer, another again; the same order on the same servo")"
printf '%s\n' '{"name": "hd1910-test", "measured": 2}' > "$work/origin/kern/servos/hd1910-test.json"
g="$(release "the servo measured anew")"
# (stages: H two of them; I another trainer and the first stage changed; J the second stage changed too)
stage_two='{"name": "stage two", "task": "stand", "iterations": 1, "envsTotal": 2, "seed": 5}'
printf '%s\n' '{"stufen": [{"name": "stage one", "task": "stand", "iterations": 1, "envsTotal": 2, "seed": 4}, '"$stage_two"']}' > "$work/origin/kern/tools/mag-auftrag.json"
h="$(release "two stages")"
sed -i 's/r.add("upright", 4.0f, upright(p));/r.add("upright", 4.5f, upright(p));/' "$tasks"
printf '%s\n' '{"stufen": [{"name": "stage one, renewed", "task": "stand", "iterations": 2, "envsTotal": 2, "seed": 4}, '"$stage_two"', {"name": "stage three", "task": "stand", "iterations": 1, "envsTotal": 2, "seed": 6}]}' > "$work/origin/kern/tools/mag-auftrag.json"
i="$(release "the trainer, another; the first stage renewed, a third behind")"
printf '%s\n' '{"stufen": [{"name": "stage one, renewed", "task": "stand", "iterations": 2, "envsTotal": 2, "seed": 4}, {"name": "stage two", "task": "stand", "iterations": 3, "envsTotal": 2, "seed": 5}]}' > "$work/origin/kern/tools/mag-auftrag.json"
j="$(release "the second stage renewed")"
# (a release like $1 whose standing order names a training to end, "replaces": $2 - on a branch of its own)
replacing() {
  local index="$work/replacing.index" blob tree commit
  blob="$(og show "$1:kern/tools/mag-auftrag.json" | python3 -c 'import json, sys; o = json.load(sys.stdin); o["replaces"] = sys.argv[1]; print(json.dumps(o))' "$2" | og hash-object -w --stdin)"
  rm -f "$index"
  GIT_INDEX_FILE="$index" og read-tree "$1"
  GIT_INDEX_FILE="$index" og update-index --cacheinfo "100644,$blob,kern/tools/mag-auftrag.json"
  tree="$(GIT_INDEX_FILE="$index" og write-tree)"
  commit="$(og commit-tree "$tree" -p "$1" -m "an order that ends the training $2")"
  og update-ref "refs/heads/replacing-${commit:0:12}" "$commit"
  # (mag has the release it is made from, and says so when it fetches: only what is new is sent. The CI's repository is
  # without the blobs of its history - asked for more than the new ones, "GitHub" here could not send them)
  git -C "$co" update-ref "refs/heads/has-${1:0:12}" "$1"
  printf '%s\n' "$commit"
}
mag_of() { "$work/origin/kern/tools/trainer_id.sh" --mag "$1"; }
service_of() { og rev-parse "$1:kern/tools/lehrer_remote.py"; }
[ "$(mag_of "$d")" = "$(mag_of "$x")" ] && [ "$(mag_of "$s")" != "$(mag_of "$x")" ] && [ "$(mag_of "$r")" != "$(mag_of "$s")" ] && [ "$(mag_of "$p")" != "$(mag_of "$r")" ] && [ "$(mag_of "$z")" != "$(mag_of "$p")" ] && [ "$(mag_of "$u")" != "$(mag_of "$z")" ] && [ "$(mag_of "$o")" != "$(mag_of "$u")" ] || fail "mag's id does not follow mag's files (and the trainer's sources)"
# mag's checkout, at X, with X built.
git clone --quiet "$work/origin" "$work/kern-lehrer"
co="$work/kern-lehrer"
git -C "$co" checkout --quiet --detach "$x"
update="$co/kern/tools/mag-lehrer-update.sh"
export KERN_LEHRER_HIP=0
export KERN_LEHRER_URL="http://127.0.0.1:$port" KERN_STUDIO_BUILD_URL="http://127.0.0.1:$live_port/build.json"
export KERN_LEHRER_UNIT_DIR="$work/units" KERN_LEHRER_LIB_DIR="$work/lib"
# root, as mag-root-install.sh meets it: systemctl and visudo answer yes, sudoers is a file here, and
# sudo runs what it is given - unless "$work/sudo-refuses" exists (a mag whose sudoers does not yet
# let the timer install).
export KERN_LEHRER_SYSTEMCTL=true KERN_LEHRER_VISUDO=true KERN_LEHRER_SUDOERS="$work/sudoers" KERN_LEHRER_USER="$(id -un)"
# mag's protection (kern/tools/mag-schutz): the system's own files of it go under here, and nothing
# of the system is run (no dkms, modprobe, sshd, apt).
export KERN_SCHUTZ_ROOT="$work/root"
mkdir -p "$work/units" "$work/lib" "$work/live" "$work/jobs" "$work/bin"
printf '%s\n' '#!/usr/bin/env bash' "[ -e '$work/sudo-refuses' ] && exit 1" '[ "$1" = -n ] && shift' '[ "$1" = -l ] && exit 0' 'exec "$@"' > "$work/bin/sudo"
chmod +x "$work/bin/sudo"
export PATH="$work/bin:$PATH"
install_root_files() {
  cp "$co/kern/tools/mag-exclusive.py" "$co/kern/tools/mag-root-install.sh" "$work/lib/"
  cp "$co"/kern/tools/mag-lehrer.service "$co"/kern/tools/mag-lehrer-update.service "$co"/kern/tools/mag-lehrer-update.timer "$work/units/"
  # (mag's protection: the gate, the slice, the OOM protection's units and what the installer keeps of the rest)
  cp "$co/kern/tools/mag-gesund.sh" "$work/lib/"
  cp "$co"/kern/tools/mag-schutz/lehrer.slice "$co"/kern/tools/mag-schutz/mag-oom-schutz.service "$co"/kern/tools/mag-schutz/mag-oom-schutz.timer "$work/units/"
  cp "$co"/kern/tools/mag-schutz/mag-rtnl-wacht.service "$co"/kern/tools/mag-schutz/mag-rtnl-wacht.timer "$work/units/"
  cp "$co"/kern/tools/mag-schutz/mag-rtnl-wacht.sh "$work/lib/schutz/" 2>/dev/null || { mkdir -p "$work/lib/schutz"; cp "$co"/kern/tools/mag-schutz/mag-rtnl-wacht.sh "$work/lib/schutz/"; }
  mkdir -p "$work/lib/schutz"
  cp "$co"/kern/tools/mag-schutz/mag-oom-schutz.sh "$co"/kern/tools/mag-schutz/oom-schutz.conf "$co"/kern/tools/mag-schutz/sshd-mag-schutz.conf \
     "$co"/kern/tools/mag-schutz/earlyoom.default "$work/lib/schutz/"
  cp -r "$co/kern/tools/mag-schutz/wext-guard" "$work/lib/schutz/"
}
install_root_files
echo "building $x (CPU) ..."
"$co/kern/tools/lehrer.sh" "$co/build-hip" > "$work/build.log" 2>&1 || { tail -20 "$work/build.log"; fail "the first build"; }
t1="$("$co/kern/tools/trainer_id.sh" "$co/build-hip/kern_lehrer")" || fail "X gives no trainer's id"
printf '%s\n' "$t1" > "$co/build-hip/BUILD"
"$co/kern/tools/trainer_id.sh" --quelle > "$co/build-hip/QUELLE"
# The ids of the other releases, as the CI would reckon them: each built (from a copy of X's build:
# only what the release changed is compiled again).
id_of() {
  rm -rf "$work/ci"; cp -r "$co" "$work/ci"
  git -C "$work/ci" checkout --quiet --detach "$1"
  "$work/ci/kern/tools/lehrer.sh" "$work/ci/build-hip" >> "$work/build.log" 2>&1 || { tail -20 "$work/build.log"; fail "the build of $1"; }
  "$work/ci/kern/tools/trainer_id.sh" "$work/ci/build-hip/kern_lehrer"
}
echo "building R, P and Z (CPU) ..."
tr="$(id_of "$r")" tp="$(id_of "$p")" t2="$(id_of "$z")"
[ "$tr" = "$t1" ] || fail "R computes as X does but has another trainer's id"
[ "$tp" = "$t1" ] || fail "P computes as X does but has another trainer's id"
[ "$t2" != "$t1" ] || fail "Z computes otherwise than X but has the same trainer's id"

# The service, as systemd keeps it: started again five... here half a second after it ends.
( while [ ! -e "$work/stop" ]; do
    python3 "$co/kern/tools/lehrer_remote.py" --binary "$co/build-hip/kern_lehrer" --build-file "$co/build-hip/BUILD" \
      --jobs "$work/jobs" --tailnet-only --port "$port" >> "$work/service.log" 2>&1 &
    echo $! > "$work/service.pid"
    wait $! || true
    sleep 0.5
  done ) &
pids+=($!)
( cd "$work/live" && exec python3 -m http.server "$live_port" --bind 127.0.0.1 > "$work/live.log" 2>&1 ) &
pids+=($!)
# A service with a training (only what the update asks: its build, its file and the job's state):
# one running, one paused. The paused one, asked to end, does what the real service does: it saves
# the training (stopped) and comes back as the checkout's service (the fifth argument).
mock() {
  python3 - "$@" > "$work/mock-$1.log" 2>&1 <<'EOF' &
import json, signal, sys
from http.server import BaseHTTPRequestHandler, HTTPServer
now = {"service": sys.argv[3], "state": sys.argv[4]}
program = sys.argv[6]
job = sys.argv[7] if len(sys.argv) > 7 else "a"
def ended(*_):
    now["service"], now["state"] = sys.argv[5], "stopped"
signal.signal(signal.SIGTERM, ended)
class H(BaseHTTPRequestHandler):
    def do_GET(self):
        body = json.dumps({"build": sys.argv[2], "service": now["service"], "program": program} if self.path == "/v1/info" else {"id": job, "state": now["state"]}).encode()
        self.send_response(200); self.send_header("Content-Length", str(len(body))); self.end_headers(); self.wfile.write(body)
    def log_message(self, *a): pass
HTTPServer(("127.0.0.1", int(sys.argv[1])), H).serve_forever()
EOF
  pids+=($!)
}
program_x="$(git hash-object "$co/build-hip/kern_lehrer")"
mock "$busy_port" "$t1" "$(service_of "$x")" running "$(service_of "$s")" "$program_x"
busy_pid=$!
mock "$paused_port" "$t1" "$(service_of "$x")" paused "$(service_of "$s")" "$program_x"
paused_pid=$!
answers() { curl -fsS --max-time 5 -H 'X-Kern-Lehrer: 1' "http://127.0.0.1:$port/v1/info" 2>/dev/null | python3 -c 'import json,sys; print(json.load(sys.stdin)[sys.argv[1]])' "$1" 2>/dev/null || true; }
for _ in $(seq 1 50); do [ "$(answers build)" = "$t1" ] && break; sleep 0.2; done
[ "$(answers build)" = "$t1" ] && [ "$(answers service)" = "$(service_of "$x")" ] || { cat "$work/service.log"; fail "the service does not answer as X"; }
head_of() { git -C "$co" rev-parse HEAD; }
auto() { KERN_LEHRER_PID="$(cat "$work/service.pid")" "$update" --auto; }
trainer_of() { case "$1" in "$x"|"$d"|"$s"|"$r"|"$p") echo "$t1";; "$z"|"$u"|"$o"|"$o2"|"$k"|"$k2"|"$k3") echo "$t2";; esac; }
live() { printf '{"sha":"%s","trainer":"%s","mag":"%s"}' "$1" "${2:-$(trainer_of "$1")}" "$(mag_of "$1")" > "$work/live/build.json"; }
# What mag is: the commit checked out, the trainer and the service file the service answers with, the trainer built.
is() { [ "$(head_of)" = "$1" ] && [ "$(answers build)" = "$2" ] && [ "$(answers service)" = "$(service_of "$1")" ] && [ "$(cat "$co/build-hip/BUILD")" = "$2" ]; }

echo "1. the release is what runs here: nothing happens, nothing is said"
live "$x"
out="$(auto 2>&1)" || fail "same release: exit $?"
[ -z "$out" ] || fail "same release said: $out"

echo "2. no release to read (the site is away): the timer's run ends quietly, mag stays"
out="$(KERN_STUDIO_BUILD_URL="http://127.0.0.1:$live_port/none.json" auto 2>&1)" || fail "unreadable release: exit $?"
is "$x" "$t1" || fail "unreadable release changed something"

echo "3. a release that changes neither the trainer nor mag's files (a document): nothing happens, nothing is said"
live "$d"
out="$(auto 2>&1)" || fail "document: exit $?"
[ -z "$out" ] || fail "document said: $out"
is "$x" "$t1" || fail "document changed something"

live "$s"
echo "4. a release for mag while a training runs: at once - checked out, the training saved as the service ends, the service starts again as it"
out="$(KERN_LEHRER_URL="http://127.0.0.1:$busy_port" KERN_LEHRER_PID="$busy_pid" "$update" --auto 2>&1)" || { echo "$out" | tail -20; fail "busy: exit $?"; }
case "$out" in *"the training on mag is saved"*"running ${s:0:7}, trainer $t1"*) ;; *) echo "$out" | tail -20; fail "busy said: $out";; esac
[ "$(head_of)" = "$s" ] || fail "busy: not checked out"

echo "5. a release that changes a file of root's on a mag that is not set up (sudo does not let the timer install): an error, nothing installed"
echo "# changed" >> "$work/units/mag-lehrer.service"
touch "$work/sudo-refuses"
set +e; out="$(auto 2>&1)"; code=$?; set -e
rm "$work/sudo-refuses"
[ "$code" = 1 ] || fail "root's file: exit $code ($out)"
case "$out" in *"mag is not set up"*) ;; *) fail "root's file said: $out";; esac
grep -q '# changed' "$work/units/mag-lehrer.service" || fail "root's file: something was installed"

echo "6. the same release on a mag that is set up, a training paused: nothing built, root's files installed, the training saved, the service starts again as the release's"
out="$(KERN_LEHRER_URL="http://127.0.0.1:$paused_port" KERN_LEHRER_PID="$paused_pid" "$update" --auto 2>&1)" || { echo "$out" | tail -20; fail "service: exit $?"; }
case "$out" in *"is built already"*"installed root's files of ${s:0:7}"*"the training on mag is saved"*"running ${s:0:7}, trainer $t1"*) ;; *) echo "$out" | tail -20; fail "service: not as expected";; esac
cmp -s "$work/units/mag-lehrer.service" "$co/kern/tools/mag-lehrer.service" || fail "root's file was not installed"
grep -q "mag-root-install.sh" "$work/sudoers" || fail "no sudoers line for the installer"
# mag's protection came with it (docs/lehrer-mag.md, "Schutz"): the gate the service and the update ask,
# the slice they run in, the OOM protection of the way in, sshd's places, earlyoom's settings, and
# the WLAN driver's guard with what loads it - each where the system reads it.
[ -x "$work/lib/mag-gesund.sh" ] || fail "protection: no gate"
[ -x "$work/lib/schutz/mag-rtnl-wacht.sh" ] && [ -f "$work/units/mag-rtnl-wacht.timer" ] || fail "protection: no watchdog for the network lock"
grep -q -- "--gate $work/lib/mag-gesund.sh\|--gate /usr/local/lib/kern-lehrer/mag-gesund.sh" "$work/units/mag-lehrer.service" || fail "protection: the service does not ask the gate"
grep -q "^Slice=lehrer.slice" "$work/units/mag-lehrer.service" && grep -q "^MemoryMax=" "$work/units/lehrer.slice" || fail "protection: no memory cap for the training"
grep -q "^ExecCondition=.*mag-gesund.sh update" "$work/units/mag-lehrer-update.service" || fail "protection: the update does not ask the gate"
grep -q "^OnBootSec=10min" "$work/units/mag-lehrer-update.timer" || fail "protection: the timer still fires two minutes after a boot"
for unit in "$work/units/tailscaled.service.d" "$work/units/s23-api.service.d" /etc/systemd/user/bambu-gateway.service.d; do
  [ "$(grep -c . "$KERN_SCHUTZ_ROOT$unit/10-mag-schutz.conf")" -ge 2 ] && grep -qx "OOMScoreAdjust=-900" "$KERN_SCHUTZ_ROOT$unit/10-mag-schutz.conf" || fail "protection: no OOM drop-in for $unit"
done
[ ! -e "$KERN_SCHUTZ_ROOT$work/units/ssh.service.d" ] || fail "protection: sshd got a drop-in (its logins would inherit it)"
grep -q "^MaxStartups 100:30:300" "$KERN_SCHUTZ_ROOT/etc/ssh/sshd_config.d/10-mag-schutz.conf" || fail "protection: sshd's places"
grep -q "kern_lehrer" "$KERN_SCHUTZ_ROOT/etc/default/earlyoom" || fail "protection: earlyoom's settings"
cmp -s "$co/kern/tools/mag-schutz/wext-guard/mag_wext_guard.c" "$KERN_SCHUTZ_ROOT/usr/src/mag-wext-guard-1.0.0/mag_wext_guard.c" || fail "protection: the guard's source"
grep -qx "mag_wext_guard" "$KERN_SCHUTZ_ROOT/etc/modules-load.d/mag-wext-guard.conf" || fail "protection: the guard is not loaded at boot"
grep -qx "softdep aic8800_fdrv pre: mag_wext_guard" "$KERN_SCHUTZ_ROOT/etc/modprobe.d/mag-wext-guard.conf" || fail "protection: the guard does not come before the driver"
# (the real service of this test, started again as the checkout's, as systemd would)
kill -TERM "$(cat "$work/service.pid")"
for _ in $(seq 1 50); do [ "$(answers service)" = "$(service_of "$s")" ] && break; sleep 0.2; done
case "$out" in *"building"*) fail "service: it built";; esac
is "$s" "$t1" || fail "service: mag is not S with the trainer it had"

echo "7. a release that changes the trainer's sources but not what it computes, nor the program: built (the same trainer), the service left as it runs"
live "$r"
pid="$(cat "$work/service.pid")"
out="$(auto 2>&1)" || { echo "$out" | tail -20; fail "same trainer: exit $?"; }
case "$out" in *"building ${r:0:7}"*"built trainer $t1"*"release ${r:0:7} is checked out; the service runs as it is"*) ;; *) echo "$out" | tail -20; fail "same trainer said: $out";; esac
is "$r" "$t1" && [ "$(cat "$work/service.pid")" = "$pid" ] || fail "same trainer: mag is not R, or the service was started again"

echo "7b. one that computes the same but is another program (faster, say): built, and the service starts again with it - the same trainer, so a training goes on"
live "$p"
out="$(auto 2>&1)" || { echo "$out" | tail -20; fail "another program: exit $?"; }
case "$out" in *"building ${p:0:7}"*"built trainer $t1"*"running ${p:0:7}, trainer $t1"*) ;; *) echo "$out" | tail -20; fail "another program said: $out";; esac
is "$p" "$t1" && [ "$(answers program)" = "$(git hash-object "$co/build-hip/kern_lehrer")" ] || fail "another program: the service does not run P's program"

echo "8. a release with another trainer: built, and the service answers with it"
live "$z"
out="$(auto 2>&1)" || { echo "$out" | tail -20; fail "trainer: exit $?"; }
case "$out" in *"building ${z:0:7}"*"built trainer $t2"*"running ${z:0:7}, trainer $t2"*) ;; *) echo "$out" | tail -20; fail "trainer: not as expected";; esac
is "$z" "$t2" || fail "trainer: mag is not Z with its trainer"

echo "8b. the next run of the timer: nothing happens"
out="$(auto 2>&1)" || fail "after the update: exit $?"
[ -z "$out" ] || fail "after the update said: $out"

echo "9. a release with a newer update script: the newer one finishes the run; the service is left running"
live "$u"
pid="$(cat "$work/service.pid")"
out="$(auto 2>&1)" || { echo "$out" | tail -20; fail "script: exit $?"; }
case "$out" in *"(newer script): release ${u:0:7} is checked out; the service runs as it is"*) ;; *) echo "$out" | tail -20; fail "script: not as expected";; esac
is "$u" "$t2" && [ "$(cat "$work/service.pid")" = "$pid" ] || fail "script: mag is not U, or the service was started again"

echo "10. a site that does not name its ids (an older one): the checkout decides, and here nothing is to do"
printf '{"sha":"%s"}' "$u" > "$work/live/build.json"
out="$(auto 2>&1)" || fail "no ids: exit $?"
case "$out" in *"the service runs as it is"*) ;; *) fail "no ids said: $out";; esac
is "$u" "$t2" || fail "no ids changed something"

echo "11. a release whose trainer the build here does not compute (the CI's id differs from mag's): said, exit 1, the service stays"
live "$u" "$(printf 'e%.0s' $(seq 1 40))"
pid="$(cat "$work/service.pid")"
set +e; out="$(auto 2>&1)"; code=$?; set -e
[ "$code" = 1 ] || { echo "$out" | tail -20; fail "other id: exit $code"; }
case "$out" in *"the release names trainer eeee"*"the build here computes $t2"*) ;; *) echo "$out" | tail -20; fail "other id said: $out";; esac
[ "$(answers build)" = "$t2" ] && [ "$(cat "$work/service.pid")" = "$pid" ] || fail "other id: the service was touched"
printf '%s\n' "$t2" > "$co/build-hip/BUILD"   # (the next release's update sees its own build again)

echo "12. two updates at once: the second one leaves"
( flock 9; sleep 3 ) 9>"$co/.git/mag-lehrer-update.lock" &
sleep 0.5
live "$x"
out="$(auto 2>&1)" || fail "locked: exit $?"
case "$out" in *"another update is running"*) ;; *) fail "locked said: $out";; esac
is "$u" "$t2" || fail "locked changed something"
wait $!

echo "13. a release with a standing order: checked out, and the service is given it - once"
live "$o"
out="$(auto 2>&1)" || { echo "$out" | tail -20; fail "order: exit $?"; }
case "$out" in *"started the standing order: a test order"*) ;; *) echo "$out" | tail -20; fail "order said: $out";; esac
case "$out" in *"it begins from nothing"*) ;; *) echo "$out" | tail -20; fail "order (the first of its kind) did not say that it begins from nothing: $out";; esac
current() { curl -fsS --max-time 5 -H 'X-Kern-Lehrer: 1' "http://127.0.0.1:$port/v1/current" | python3 -c 'import json,sys; j=json.load(sys.stdin); c=j["config"]; print(j["id"], c["task"], c["iterations"], c["seed"], c["envs"] == max(1, 2 // j["workers"]))'; }
first="$(current)" || fail "order: no current job"
case "$first" in *" stand 1 3 True") ;; *) fail "order: the job is not the order's: $first";; esac
echo "13b. the next run of the timer: the order is not given again, whatever became of its job"
for _ in $(seq 1 100); do case "$(curl -fsS --max-time 5 -H 'X-Kern-Lehrer: 1' "http://127.0.0.1:$port/v1/current" | python3 -c 'import json,sys; print(json.load(sys.stdin)["state"])')" in done|stopped|error|failed) break;; esac; sleep 0.3; done
out="$(auto 2>&1)" || fail "order again: exit $?"
[ -z "$out" ] || fail "order again said: $out"
[ "$(current)" = "$first" ] || fail "order again: another job"
echo "13c. the order as stages: the first is given, the second when the first has ended, each once"
ended() { for _ in $(seq 1 100); do case "$(curl -fsS --max-time 5 -H 'X-Kern-Lehrer: 1' "http://127.0.0.1:$port/v1/current" | python3 -c 'import json,sys; print(json.load(sys.stdin)["state"])')" in done|stopped|error|failed) return 0;; esac; sleep 0.3; done; return 1; }
live "$o2"
out="$(auto 2>&1)" || { echo "$out" | tail -20; fail "stages: exit $?"; }
case "$out" in *"started the standing order: stage one"*) ;; *) echo "$out" | tail -20; fail "stages said: $out";; esac
case "$out" in *"stage two"*) fail "stages: the second was given with the first: $out";; esac
case "$(current)" in *" stand 1 4 True") ;; *) fail "stages: the job is not stage one's: $(current)";; esac
ended || fail "stages: stage one did not end"
out="$(auto 2>&1)" || fail "stage two: exit $?"
case "$out" in *"started the standing order: stage two"*) ;; *) echo "$out" | tail -20; fail "stage two said: $out";; esac
case "$(current)" in *" stand 1 5 True") ;; *) fail "stage two: the job is not stage two's: $(current)";; esac
ended || fail "stages: stage two did not end"
out="$(auto 2>&1)" || fail "stages again: exit $?"
[ -z "$out" ] || fail "stages again said: $out"
echo "13c2. another trainer: a stage that ended by its checks is not trained again, one that did not is"
# (the two stages as given under an earlier trainer: their keys name it, and their jobs are that trainer's)
auftrag="$co/build-hip/.auftrag"
cp "$auftrag" "$work/auftrag.kept"
one="$(tail -n 2 "$auftrag" | head -n 1)"; two="$(tail -n 1 "$auftrag")"
earlier=0000000000000000000000000000000000000000
head -n -2 "$work/auftrag.kept" > "$auftrag"
printf '%s %s\n%s %s\n' "${one% *}" "$earlier" "${two% *}" "$earlier" >> "$auftrag"
job_one="$(python3 -c 'import sys, uuid; print(uuid.uuid5(uuid.NAMESPACE_URL, "kern-lehrer-auftrag " + sys.argv[1] + " " + sys.argv[2]))' "${one% *}" "$earlier")"
cp "$co/build-hip/netz-pruefung.log" "$work/pruefung.kept" 2>/dev/null || : > "$work/pruefung.kept"
printf '2026-12-17 08:23 netz/stand-%s-5000 ended: the last 3 networks passed\n' "${job_one:0:8}" >> "$co/build-hip/netz-pruefung.log"
out="$(auto 2>&1)" || { echo "$out" | tail -20; fail "passed stage: exit $?"; }
case "$out" in *"stage one"*) echo "$out" | tail -20; fail "a stage that ended by its checks was trained again under another trainer: $out";; esac
case "$out" in *"started the standing order: stage two"*) ;; *) echo "$out" | tail -20; fail "passed stage said: $out";; esac
ended || fail "passed stage: stage two did not end"
# (without that end in the log, the stage is the new trainer's to train - as ever)
cp "$work/pruefung.kept" "$co/build-hip/netz-pruefung.log"
out="$(auto 2>&1)" || { echo "$out" | tail -20; fail "stage of another trainer: exit $?"; }
# (here the service knows that job already - this trainer trained it in 13c - and says so: it was asked)
job_now="$(python3 -c 'import sys, uuid; print(uuid.uuid5(uuid.NAMESPACE_URL, "kern-lehrer-auftrag " + sys.argv[1]))' "$one")"
case "$out" in *"$job_now"*) ;; *) echo "$out" | tail -20; fail "a stage of another trainer that did not end by its checks was not given to this one: $out";; esac
cp "$work/auftrag.kept" "$auftrag"
echo "13d. an order the service refuses: the log says why, and it is asked again on the next run"
live "$k"
out="$(auto 2>&1)" || { echo "$out" | tail -20; fail "refused: exit $?"; }
case "$out" in *"the service did not take the standing order: the one network learns from the walking and the stand-up network of servo xl330"*) ;; *) echo "$out" | tail -20; fail "refused said: $out";; esac
out="$(auto 2>&1)" || fail "refused again: exit $?"
case "$out" in *"the service did not take the standing order: the one network learns from"*) ;; *) echo "$out" | tail -20; fail "refused again said: $out";; esac
echo "13e. a stage that begins as a network (startFrom): given with it, and the log says so"
live "$k2"
out="$(auto 2>&1)" || { echo "$out" | tail -20; fail "from a network: exit $?"; }
case "$out" in *"started the standing order: a stand-up order from a network"*'"initStd": 0.2, "startFrom": "alpha_stand"'*"it begins as the network alpha_stand (startFrom)"*) ;; *) echo "$out" | tail -20; fail "from a network said: $out";; esac
ended || fail "from a network: its training did not end"
echo "13f. a stage that departs from Pollen's recipe without a word of who agreed: not started, not asked of the service, and the log says what departs"
live "$k3"
cp "$auftrag" "$work/auftrag.before"
for again in "" " again"; do
  out="$(auto 2>&1)" || { echo "$out" | tail -20; fail "departs$again: exit $?"; }
  case "$out" in *"the standing order is not started: "*"departs from Pollen's recipe: begins as another network (startFrom alpha_stand)"*) ;; *) echo "$out" | tail -20; fail "departs$again said: $out";; esac
  case "$out" in *"started the standing order"*|*"the service did not take"*) echo "$out" | tail -20; fail "departs$again: the service was asked";; esac
done
cmp -s "$auftrag" "$work/auftrag.before" || fail "departs: the stage counts as given"
git -C "$co" checkout --quiet --detach "$o"   # (mag's checkout with the one order again, for 14)
echo "14. a release with another trainer and the same standing order while the standing order's training runs: it waits - nothing checked out, nothing said but that"
order_job="$(python3 -c 'import sys, uuid; print(uuid.uuid5(uuid.NAMESPACE_URL, "kern-lehrer-auftrag " + sys.argv[1] + " " + sys.argv[2]))' "$(git -C "$co" hash-object "$co/kern/tools/mag-auftrag.json")" "$t2")"
mock "$order_port" "$t2" "$(service_of "$o")" running "$(service_of "$o")" "$(git hash-object "$co/build-hip/kern_lehrer")" "$order_job"
order_pid=$!
for _ in $(seq 1 50); do curl -fsS --max-time 2 "http://127.0.0.1:$order_port/v1/info" > /dev/null 2>&1 && break; sleep 0.1; done
live "$w" "$t1"   # (another trainer than the running one)
out="$(KERN_LEHRER_URL="http://127.0.0.1:$order_port" KERN_LEHRER_PID="$order_pid" "$update" --auto 2>&1)" || { echo "$out" | tail -20; fail "waits: exit $?"; }
case "$out" in *"release ${w:0:7} waits while the standing order's training is under way"*) ;; *) echo "$out" | tail -20; fail "waits said: $out";; esac
[ "$(head_of)" = "$o" ] || fail "waits: something was checked out"
kill -0 "$order_pid" || fail "waits: the service was ended"
echo "14b. another training than the order's (one from the Studio): the release does not wait - it is checked out (the build then is cut short here)"
live "$x"
mock "$((order_port + 1))" "$t2" "$(service_of "$o")" running "$(service_of "$o")" "$(git hash-object "$co/build-hip/kern_lehrer")" "b"
for _ in $(seq 1 50); do curl -fsS --max-time 2 "http://127.0.0.1:$((order_port + 1))/v1/info" > /dev/null 2>&1 && break; sleep 0.1; done
set +e; out="$(KERN_LEHRER_URL="http://127.0.0.1:$((order_port + 1))" timeout 25 "$update" --auto 2>&1)"; set -e
case "$out" in *"waits while"*) echo "$out" | tail -20; fail "another training: the release waited";; esac
[ "$(head_of)" = "$x" ] || { echo "$out" | tail -20; fail "another training: X was not checked out"; }
waits() { # port commit what: the release waits - said, nothing checked out, whatever it brings
  local before; before="$(head_of)"
  out="$(KERN_LEHRER_URL="http://127.0.0.1:$1" "$update" --auto 2>&1)" || { echo "$out" | tail -20; fail "$3: exit $?"; }
  case "$out" in *"release ${2:0:7} waits while the standing order's training is under way"*) ;; *) echo "$out" | tail -20; fail "$3 said: $out";; esac
  [ "$(head_of)" = "$before" ] || fail "$3: something was checked out"
}
echo "14c. a release that renews the standing order waits too, and so does one with the running trainer (a file of mag's): the training runs through"
git -C "$co" checkout --quiet --detach "$o"   # (mag's checkout with the order, as in 14)
live "$n" "$t1"; waits "$order_port" "$n" "renewed order"
live "$n" "$t2"; waits "$order_port" "$n" "the same trainer"
echo "14c2. only a release whose order names that very training (replaces) ends it"
other="$(replacing "$n" "$(printf '%s' "$order_job" | tr '0-9a-f' '1-9a-f0')")"; live "$other" "$t1"; waits "$order_port" "$other" "names another training"
named="$(replacing "$n" "${order_job:0:8}")"; live "$named" "$t1"
set +e; out="$(KERN_LEHRER_URL="http://127.0.0.1:$order_port" timeout 25 "$update" --auto 2>&1)"; set -e
case "$out" in *"waits while"*) echo "$out" | tail -20; fail "names it: the release waited";; esac
[ "$(head_of)" = "$named" ] || { echo "$out" | tail -20; fail "names it: it was not checked out"; }
echo "14d. the order trains on one's own servo (kern/servos/<name>.json): a release with another trainer that leaves order and profile waits"
git -C "$co" fetch --quiet origin
git -C "$co" checkout --quiet --detach "$e"   # (mag's checkout with the order on its own servo)
servo_note="$(printf '%s %s\n' "$(git -C "$co" rev-parse "$e:kern/tools/mag-auftrag.json")" "$(git -C "$co" rev-parse "$e:kern/servos/hd1910-test.json")" | git hash-object --stdin)"
servo_job="$(python3 -c 'import sys, uuid; print(uuid.uuid5(uuid.NAMESPACE_URL, "kern-lehrer-auftrag " + sys.argv[1] + " " + sys.argv[2]))' "$servo_note" "$t2")"
mock "$servo_port" "$t2" "$(service_of "$e")" running "$(service_of "$e")" "$(git hash-object "$co/build-hip/kern_lehrer")" "$servo_job"
for _ in $(seq 1 50); do curl -fsS --max-time 2 "http://127.0.0.1:$servo_port/v1/info" > /dev/null 2>&1 && break; sleep 0.1; done
live "$f" "$t1"
out="$(KERN_LEHRER_URL="http://127.0.0.1:$servo_port" "$update" --auto 2>&1)" || { echo "$out" | tail -20; fail "own servo, waits: exit $?"; }
case "$out" in *"release ${f:0:7} waits while the standing order's training is under way"*) ;; *) echo "$out" | tail -20; fail "own servo, waits said: $out";; esac
[ "$(head_of)" = "$e" ] || fail "own servo, waits: something was checked out"
echo "14e. the servo measured anew (another profile under its name): the release waits - the training keeps the robot it began with"
live "$g" "$t1"; waits "$servo_port" "$g" "servo measured anew"
echo "14f. stages: the second is under way - a release with another trainer that renews the first and puts a third behind waits"
git -C "$co" fetch --quiet origin
git -C "$co" checkout --quiet --detach "$h"
stage_note="$(printf '%s' "$stage_two" | python3 -c 'import json,sys; print(json.dumps(json.load(sys.stdin), sort_keys=True, separators=(",", ":"), ensure_ascii=True))' | git hash-object --stdin)"
stage_job="$(python3 -c 'import sys, uuid; print(uuid.uuid5(uuid.NAMESPACE_URL, "kern-lehrer-auftrag " + sys.argv[1] + " " + sys.argv[2]))' "$stage_note" "$t2")"
mock "$stage_port" "$t2" "$(service_of "$h")" running "$(service_of "$h")" "$(git hash-object "$co/build-hip/kern_lehrer")" "$stage_job"
for _ in $(seq 1 50); do curl -fsS --max-time 2 "http://127.0.0.1:$stage_port/v1/info" > /dev/null 2>&1 && break; sleep 0.1; done
live "$i" "$t1"
out="$(KERN_LEHRER_URL="http://127.0.0.1:$stage_port" "$update" --auto 2>&1)" || { echo "$out" | tail -20; fail "stage under way, waits: exit $?"; }
case "$out" in *"release ${i:0:7} waits while the standing order's training is under way"*) ;; *) echo "$out" | tail -20; fail "stage under way, waits said: $out";; esac
[ "$(head_of)" = "$h" ] || fail "stage under way, waits: something was checked out"
echo "14g. the stage under way itself renewed: the release waits"
live "$j" "$t1"; waits "$stage_port" "$j" "stage renewed"
echo "15. mag reports how it trains: a commit on mag/bericht in the origin after each other (no force), bericht.txt"
git -C "$work/origin" show mag/bericht:bericht.txt 2>/dev/null | grep -q "^Bericht von mag" || fail "the updater's runs sent no report to mag/bericht"
before="$(git -C "$work/origin" rev-parse mag/bericht)"
KERN_BERICHT_EVERY=0 "$co/kern/tools/mag-bericht.sh" "$co"
after="$(git -C "$work/origin" rev-parse mag/bericht)"
[ "$after" != "$before" ] && [ "$(git -C "$work/origin" rev-parse "$after^")" = "$before" ] || fail "the next report is not a commit after the last"
git -C "$work/origin" show mag/bericht:bericht.txt | grep -q "^Checkout: $(git -C "$co" rev-parse HEAD)" || fail "the report does not name the checkout"
KERN_BERICHT_EVERY=3600 "$co/kern/tools/mag-bericht.sh" "$co"
[ "$(git -C "$work/origin" rev-parse mag/bericht)" = "$after" ] || fail "a report within the hour went out (KERN_BERICHT_EVERY)"
echo "15b. every 500 rounds the newest network goes to netz/<task>-<run>-<round> (n.onnx), once, beside another run's round"
job=0123abcd-0000-4000-8000-00000000abcd
mkdir -p "$work/jobs/$job"
printf 'onnx of round 1250' > "$work/jobs/$job/network.onnx"
echo 1250 > "$work/netz_round"
cat > "$work/netz_mock.py" <<'PY'
import json, sys
from http.server import BaseHTTPRequestHandler, HTTPServer
work, port = sys.argv[1], int(sys.argv[2])
class H(BaseHTTPRequestHandler):
    def log_message(self, *a): pass
    def do_GET(self):
        it = int(open(work + "/netz_round").read())
        try: passes = int(open(work + "/netz_passes").read())
        except OSError: passes = 0
        try: not_before = int(open(work + "/netz_not_before").read())
        except OSError: not_before = 0
        try: kind = open(work + "/netz_kind").read().strip()
        except OSError: kind = "velocity"
        config = {"endAfterPasses": passes} if passes else {}
        if not_before: config["endNotBefore"] = not_before
        body = json.dumps({"id": "0123abcd-0000-4000-8000-00000000abcd", "networkIteration": it, "taskKind": kind, "state": "running",
                           "config": config}).encode()
        self.send_response(200); self.send_header("Content-Type", "application/json"); self.send_header("Content-Length", str(len(body))); self.end_headers(); self.wfile.write(body)
    def do_POST(self):
        open(work + "/netz_stop", "a").write(self.path + "\n")
        body = b"{}"
        self.send_response(200); self.send_header("Content-Type", "application/json"); self.send_header("Content-Length", str(len(body))); self.end_headers(); self.wfile.write(body)
HTTPServer(("127.0.0.1", port), H).serve_forever()
PY
python3 "$work/netz_mock.py" "$work" "$netz_port" > /dev/null 2>&1 &
pids+=($!)
up=0
for _ in $(seq 1 300); do curl -fsS --max-time 2 "http://127.0.0.1:$netz_port/v1/current" > /dev/null 2>&1 && { up=1; break; }; sleep 0.1; done
[ "$up" = 1 ] || fail "the mock service of 15b did not start"
netz() { KERN_BERICHT_EVERY=3600 KERN_LEHRER_URL="http://127.0.0.1:$netz_port" KERN_LEHRER_JOBS="$work/jobs" "$co/kern/tools/mag-bericht.sh" "$co"; }
netz
if [ "$(git -C "$work/origin" show netz/velocity-0123abcd-1250:n.onnx 2>/dev/null)" != "onnx of round 1250" ]; then
  curl -sS --max-time 5 -H 'X-Kern-Lehrer: 1' "http://127.0.0.1:$netz_port/v1/current" || true
  KERN_BERICHT_EVERY=3600 KERN_LEHRER_URL="http://127.0.0.1:$netz_port" KERN_LEHRER_JOBS="$work/jobs" bash -x "$co/kern/tools/mag-bericht.sh" "$co" 2>&1 | grep -v '^++ *python3\|^import\|^try\|^    \|^except\|^job, it\|^if re' | head -60
  fail "the network of round 1250 did not go to netz/velocity-0123abcd-1250"
fi
# (a walking network is checked before it goes out: what the check said - here that this is no network - is the branch's second file, and a line in the log)
git -C "$work/origin" show netz/velocity-0123abcd-1250:pruefung.txt 2>/dev/null | grep -q "kern_lehrer --eval n.onnx --task velocity --profil xl330" || fail "the network of round 1250 went out without its check (pruefung.txt)"
grep -q "netz/velocity-0123abcd-1250 verdict: none" "$co/build-hip/netz-pruefung.log" || fail "the check of round 1250 is not in build-hip/netz-pruefung.log"
git -C "$work/origin" for-each-ref --format='%(refname)' 'refs/heads/netz/*bestanden' | grep -q . && fail "a network that did not pass went to netz/...-bestanden"
echo 1400 > "$work/netz_round"
netz
git -C "$work/origin" for-each-ref --format='%(refname)' 'refs/heads/netz/*1400' | grep -q . && fail "a network went out before the next 500 rounds"
# (an earlier run's round 1500, as mag has it from runs before: this run's round 1500 goes out beside it)
git -C "$work/origin" branch -q netz/velocity-1500 "$(git -C "$work/origin" rev-parse netz/velocity-0123abcd-1250)"
echo 1500 > "$work/netz_round"
printf 'onnx of round 1500' > "$work/jobs/$job/network.onnx"
netz
[ "$(git -C "$work/origin" show netz/velocity-0123abcd-1500:n.onnx 2>/dev/null)" = "onnx of round 1500" ] || fail "the network of round 1500 did not go to netz/velocity-0123abcd-1500"
echo "15c. a network that passes is kept on mag with the learner of its round; a run that ends by its checks is asked to end after so many passed in a row"
printf '#!/bin/sh\necho "verdict: PASS (a test)"\n' > "$work/pruefer"
chmod +x "$work/pruefer"
kept="$co/build-hip/bestanden/velocity-xl330"
echo 2 > "$work/netz_passes"
for round in 2000 2500; do
  printf 'onnx of round %s' "$round" > "$work/jobs/$job/network.onnx"
  printf 'learner of round %s' "$round" > "$work/jobs/$job/learner.ckpt"
  echo "$round" > "$work/netz_round"
  KERN_NETZ_PRUEFER="$work/pruefer" netz
  [ "$(cat "$kept/n.onnx" 2>/dev/null)" = "onnx of round $round" ] && [ "$(cat "$kept/learner.ckpt" 2>/dev/null)" = "learner of round $round" ] &&
    grep -q "^$job $round verdict: PASS" "$kept/stand.txt" || fail "the passed network of round $round is not kept with its learner in build-hip/bestanden/velocity-xl330"
  [ "$(git -C "$work/origin" show netz/velocity-xl330-bestanden:n.onnx 2>/dev/null)" = "onnx of round $round" ] || fail "the passed network of round $round is not netz/velocity-xl330-bestanden"
  if [ "$round" = 2000 ]; then [ ! -e "$work/netz_stop" ] || fail "the run was asked to end after one passed network of two (the round before did not pass)"; fi
done
[ "$(cat "$work/netz_stop" 2>/dev/null)" = "/v1/jobs/$job/stop" ] || fail "the run was not asked to end after two passed networks in a row: $(cat "$work/netz_stop" 2>/dev/null)"
grep -q "netz/velocity-0123abcd-2500 ended: the last 2 networks passed" "$co/build-hip/netz-pruefung.log" || fail "that the run was ended is not in build-hip/netz-pruefung.log"
[ ! -e "$co/build-hip/.netz-learner.ckpt" ] || fail "the learner's working copy was left behind"
echo "15d. ... and not before a round (endNotBefore): only the checks from that round on count"
rm -f "$work/netz_stop"
echo 3000 > "$work/netz_not_before"
for round in 3000 3500; do
  printf 'onnx of round %s' "$round" > "$work/jobs/$job/network.onnx"
  printf 'learner of round %s' "$round" > "$work/jobs/$job/learner.ckpt"
  echo "$round" > "$work/netz_round"
  KERN_NETZ_PRUEFER="$work/pruefer" netz
  # (rounds 2000 and 2500 passed too: without the round, 3000 would be the third passed in a row)
  if [ "$round" = 3000 ]; then [ ! -e "$work/netz_stop" ] || fail "the run was asked to end at round 3000 on checks from before round 3000"; fi
done
[ "$(cat "$work/netz_stop" 2>/dev/null)" = "/v1/jobs/$job/stop" ] || fail "the run was not asked to end after two passed networks from round 3000 on: $(cat "$work/netz_stop" 2>/dev/null)"
echo "15e. a network that passes before the checks count does not take the passed network's place"
echo 5000 > "$work/netz_not_before"
rm -f "$work/netz_stop"
printf 'onnx of round 4000' > "$work/jobs/$job/network.onnx"
printf 'learner of round 4000' > "$work/jobs/$job/learner.ckpt"
echo 4000 > "$work/netz_round"
KERN_NETZ_PRUEFER="$work/pruefer" netz
[ "$(git -C "$work/origin" show netz/velocity-0123abcd-4000:n.onnx 2>/dev/null)" = "onnx of round 4000" ] || fail "the network of round 4000 did not go out as its run's"
grep -q "netz/velocity-0123abcd-4000 verdict: PASS" "$co/build-hip/netz-pruefung.log" || fail "the check of round 4000 is not in the log"
[ "$(git -C "$work/origin" show netz/velocity-xl330-bestanden:n.onnx 2>/dev/null)" = "onnx of round 3500" ] || fail "a network from before the checks count became netz/velocity-xl330-bestanden"
[ "$(cat "$kept/n.onnx" 2>/dev/null)" = "onnx of round 3500" ] && grep -q "^$job 3500 " "$kept/stand.txt" || fail "a network from before the checks count replaced the kept one on mag"
[ ! -e "$work/netz_stop" ] || fail "the run was asked to end on a check that does not count"
echo "15f. a stand-up network that passes is checked as velstand's stand teacher too; its verdict is kept beside it, not counted as a check"
echo standup > "$work/netz_kind"
rm -f "$work/netz_stop" "$work/netz_passes" "$work/netz_not_before"
printf '#!/bin/sh\ncase " $* " in *" --als-lehrer "*) echo "verdict: FAIL (not up from back)";; *) echo "verdict: PASS (a test)";; esac\necho "$*" >> %s/pruefer_args\n' "$work" > "$work/pruefer"
printf 'standup onnx of round 4500' > "$work/jobs/$job/network.onnx"
printf 'standup learner of round 4500' > "$work/jobs/$job/learner.ckpt"
echo 4500 > "$work/netz_round"   # (the next 500 rounds: round 4000 went out in 15e)
KERN_NETZ_PRUEFER="$work/pruefer" netz
stood="$co/build-hip/bestanden/standup-xl330"
[ "$(cat "$stood/n.onnx" 2>/dev/null)" = "standup onnx of round 4500" ] || fail "the passed stand-up network was not kept"
grep -q -- "--eval n.onnx --task velstand --als-lehrer --profil xl330" "$work/pruefer_args" || fail "the stand-up network was not checked as velstand's teacher: $(cat "$work/pruefer_args")"
grep -q "^$job 4500 verdict: FAIL (not up from back)" "$stood/als-lehrer.txt" || fail "its verdict as the teacher is not beside it: $(cat "$stood/als-lehrer.txt" 2>/dev/null)"
grep -q "netz/standup-0123abcd-4500 as velstand's stand teacher: FAIL (not up from back)" "$co/build-hip/netz-pruefung.log" || fail "its verdict as the teacher is not in the log"
[ "$(grep -c "netz/standup-0123abcd-4500.* verdict: " "$co/build-hip/netz-pruefung.log")" = 1 ] || fail "the check as the teacher counts as a check of the run"
rm -f "$work/netz_kind"
echo "mag follows the Studio's release: passed"
