#!/usr/bin/env bash
# mag follows the Studio's build by itself (kern/tools/mag-lehrer-update.sh --auto, docs/lehrer-mag.md).
# The whole of it without mag: a checkout of its own at this commit, the real service
# (lehrer_remote.py --build-file) kept running the way systemd keeps it (started again when it
# ends), a "live" build.json, and a real build of kern_lehrer (CPU). Run from the repository:
#   kern/tests/mag_update_test.sh [work-dir]
set -euo pipefail
repo="$(cd "$(dirname "$0")/../.." && pwd)"
work="${1:-$(mktemp -d)}"
mkdir -p "$work"
work="$(cd "$work" && pwd)"
port=18799 live_port=18800 busy_port=18801
fail() { echo "FAILED: $*" >&2; exit 1; }
pids=()
cleanup() {
  touch "$work/stop"
  for p in "${pids[@]}" $(cat "$work/service.pid" 2>/dev/null || true); do kill "$p" 2>/dev/null || true; done
}
trap cleanup EXIT

# "GitHub": this commit X and four releases after it - D changes a document, S the service's file,
# Z a source of the trainer, U the update's own script.
git clone --quiet --no-hardlinks "$repo" "$work/origin"
og() { git -C "$work/origin" -c user.name=test -c user.email=test@example.com "$@"; }
release() { og add -A; og commit --quiet -m "$1"; og rev-parse HEAD; }
x="$(og rev-parse HEAD)"
echo "a note" > "$work/origin/kern/docs/a-note.md";                           d="$(release "a document")"
echo "# a remark" >> "$work/origin/kern/tools/lehrer_remote.py";              s="$(release "the service")"
echo "// a remark" >> "$work/origin/kern/tools/kern_lehrer.cpp";              z="$(release "the trainer")"
sed -i 's/^say() { echo "Kern Lehrer on mag: /say() { echo "Kern Lehrer on mag (newer script): /' "$work/origin/kern/tools/mag-lehrer-update.sh"
u="$(release "the update itself")"
trainer_of() { "$work/origin/kern/tools/trainer_id.sh" "$1"; }
mag_of() { "$work/origin/kern/tools/trainer_id.sh" --mag "$1"; }
service_of() { og rev-parse "$1:kern/tools/lehrer_remote.py"; }
t1="$(trainer_of "$x")" t2="$(trainer_of "$z")"
[ "$(trainer_of "$d")" = "$t1" ] && [ "$(trainer_of "$s")" = "$t1" ] && [ "$t2" != "$t1" ] && [ "$(trainer_of "$u")" = "$t2" ] || fail "the trainer's id does not follow the trainer's sources"
[ "$(mag_of "$d")" = "$(mag_of "$x")" ] && [ "$(mag_of "$s")" != "$(mag_of "$x")" ] && [ "$(mag_of "$z")" = "$(mag_of "$s")" ] && [ "$(mag_of "$u")" != "$(mag_of "$z")" ] || fail "mag's id does not follow mag's files"
# mag's checkout, at X, with X built.
git clone --quiet "$work/origin" "$work/kern-lehrer"
co="$work/kern-lehrer"
git -C "$co" checkout --quiet --detach "$x"
update="$co/kern/tools/mag-lehrer-update.sh"
export KERN_LEHRER_HIP=0
export KERN_LEHRER_URL="http://127.0.0.1:$port" KERN_STUDIO_BUILD_URL="http://127.0.0.1:$live_port/build.json"
export KERN_LEHRER_UNIT_DIR="$work/units" KERN_LEHRER_LIB_DIR="$work/lib"
mkdir -p "$work/units" "$work/lib" "$work/live" "$work/jobs"
install_root_files() {
  cp "$co/kern/tools/mag-exclusive.py" "$work/lib/"
  cp "$co"/kern/tools/mag-lehrer.service "$co"/kern/tools/mag-lehrer-update.service "$co"/kern/tools/mag-lehrer-update.timer "$work/units/"
}
install_root_files
echo "building $x (CPU) ..."
"$co/kern/tools/lehrer.sh" "$co/build-hip" > "$work/build.log" 2>&1 || { tail -20 "$work/build.log"; fail "the first build"; }
printf '%s\n' "$t1" > "$co/build-hip/BUILD"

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
# A service that has a training running (only what the update asks: its build and the job's state).
python3 - "$busy_port" "$t1" "$(service_of "$x")" > "$work/busy.log" 2>&1 <<'EOF' &
import json, sys
from http.server import BaseHTTPRequestHandler, HTTPServer
class H(BaseHTTPRequestHandler):
    def do_GET(self):
        body = json.dumps({"build": sys.argv[2], "service": sys.argv[3]} if self.path == "/v1/info" else {"id": "a", "state": "running"}).encode()
        self.send_response(200); self.send_header("Content-Length", str(len(body))); self.end_headers(); self.wfile.write(body)
    def log_message(self, *a): pass
HTTPServer(("127.0.0.1", int(sys.argv[1])), H).serve_forever()
EOF
pids+=($!)
answers() { curl -fsS --max-time 5 -H 'X-Kern-Lehrer: 1' "http://127.0.0.1:$port/v1/info" 2>/dev/null | python3 -c 'import json,sys; print(json.load(sys.stdin)[sys.argv[1]])' "$1" 2>/dev/null || true; }
for _ in $(seq 1 50); do [ "$(answers build)" = "$t1" ] && break; sleep 0.2; done
[ "$(answers build)" = "$t1" ] && [ "$(answers service)" = "$(service_of "$x")" ] || { cat "$work/service.log"; fail "the service does not answer as X"; }
head_of() { git -C "$co" rev-parse HEAD; }
auto() { KERN_LEHRER_PID="$(cat "$work/service.pid")" "$update" --auto; }
live() { printf '{"sha":"%s","trainer":"%s","mag":"%s"}' "$1" "$(trainer_of "$1")" "$(mag_of "$1")" > "$work/live/build.json"; }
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
echo "4. a release for mag while a training runs: it waits, mag stays"
out="$(KERN_LEHRER_URL="http://127.0.0.1:$busy_port" auto 2>&1)" || fail "busy: exit $?"
case "$out" in *"waiting for the running training"*) ;; *) fail "busy said: $out";; esac
is "$x" "$t1" || fail "busy changed something"

echo "5. a release that changes a file of root's: said, exit 3, mag stays"
echo "# changed" >> "$work/units/mag-lehrer.service"
set +e; out="$(auto 2>&1)"; code=$?; set -e
[ "$code" = 3 ] || fail "root's file: exit $code ($out)"
case "$out" in *"Run once by hand"*) ;; *) fail "root's file said: $out";; esac
is "$x" "$t1" || fail "root's file changed something"
install_root_files

echo "6. a release with another service file, the same trainer: checked out, nothing built, the service starts again as it"
out="$(auto 2>&1)" || { echo "$out" | tail -20; fail "service: exit $?"; }
case "$out" in *"is built already"*"running ${s:0:7}, trainer $t1"*) ;; *) echo "$out" | tail -20; fail "service: not as expected";; esac
case "$out" in *"building"*) fail "service: it built";; esac
is "$s" "$t1" || fail "service: mag is not S with the trainer it had"

echo "7. a release with another trainer: built, and the service answers with it"
live "$z"
out="$(auto 2>&1)" || { echo "$out" | tail -20; fail "trainer: exit $?"; }
case "$out" in *"building trainer $t2"*"running ${z:0:7}, trainer $t2"*) ;; *) echo "$out" | tail -20; fail "trainer: not as expected";; esac
is "$z" "$t2" || fail "trainer: mag is not Z with its trainer"

echo "8. the next run of the timer: nothing happens"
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

echo "11. two updates at once: the second one leaves"
( flock 9; sleep 3 ) 9>"$co/.git/mag-lehrer-update.lock" &
sleep 0.5
live "$x"
out="$(auto 2>&1)" || fail "locked: exit $?"
case "$out" in *"another update is running"*) ;; *) fail "locked said: $out";; esac
is "$u" "$t2" || fail "locked changed something"
wait $!
echo "mag follows the Studio's release: passed"
