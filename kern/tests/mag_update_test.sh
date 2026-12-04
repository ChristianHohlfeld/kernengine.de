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

# "GitHub": this commit X, and a release Y after it.
git clone --quiet --no-hardlinks "$repo" "$work/origin"
x="$(git -C "$work/origin" rev-parse HEAD)"
git -C "$work/origin" -c user.name=test -c user.email=test@example.com commit --quiet --allow-empty -m "a release"
y="$(git -C "$work/origin" rev-parse HEAD)"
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
printf '%s\n' "$x" > "$co/build-hip/BUILD"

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
python3 - "$busy_port" "$x" > "$work/busy.log" 2>&1 <<'EOF' &
import json, sys
from http.server import BaseHTTPRequestHandler, HTTPServer
class H(BaseHTTPRequestHandler):
    def do_GET(self):
        body = json.dumps({"build": sys.argv[2]} if self.path == "/v1/info" else {"id": "a", "state": "running"}).encode()
        self.send_response(200); self.send_header("Content-Length", str(len(body))); self.end_headers(); self.wfile.write(body)
    def log_message(self, *a): pass
HTTPServer(("127.0.0.1", int(sys.argv[1])), H).serve_forever()
EOF
pids+=($!)
answers() { curl -fsS --max-time 5 -H 'X-Kern-Lehrer: 1' "http://127.0.0.1:$port/v1/info" 2>/dev/null | python3 -c 'import json,sys; print(json.load(sys.stdin)["build"])' 2>/dev/null || true; }
for _ in $(seq 1 50); do [ "$(answers)" = "$x" ] && break; sleep 0.2; done
[ "$(answers)" = "$x" ] || { cat "$work/service.log"; fail "the service does not answer with X"; }
head_of() { git -C "$co" rev-parse HEAD; }
auto() { KERN_LEHRER_PID="$(cat "$work/service.pid")" "$update" --auto; }

echo "1. the live build is the running one: nothing happens, nothing is said"
printf '{"sha":"%s"}' "$x" > "$work/live/build.json"
out="$(auto 2>&1)" || fail "same build: exit $?"
[ -z "$out" ] || fail "same build said: $out"

echo "2. no live build to read (the site is away): the timer's run ends quietly, the service stays"
out="$(KERN_STUDIO_BUILD_URL="http://127.0.0.1:$live_port/none.json" auto 2>&1)" || fail "unreadable live build: exit $?"
[ "$(answers)" = "$x" ] && [ "$(head_of)" = "$x" ] || fail "unreadable live build changed something"

printf '{"sha":"%s"}' "$y" > "$work/live/build.json"
echo "3. a release while a training runs: it waits, checkout and service stay"
out="$(KERN_LEHRER_URL="http://127.0.0.1:$busy_port" auto 2>&1)" || fail "busy: exit $?"
case "$out" in *"waiting for the running training"*) ;; *) fail "busy said: $out";; esac
[ "$(head_of)" = "$x" ] && [ "$(answers)" = "$x" ] || fail "busy changed something"

echo "4. a release that changes a file of root's: said, exit 3, checkout and service stay"
echo "# changed" >> "$work/units/mag-lehrer.service"
set +e; out="$(auto 2>&1)"; code=$?; set -e
[ "$code" = 3 ] || fail "root's file: exit $code ($out)"
case "$out" in *"Run once by hand"*) ;; *) fail "root's file said: $out";; esac
[ "$(head_of)" = "$x" ] && [ "$(answers)" = "$x" ] || fail "root's file changed something"
install_root_files

echo "5. a release, mag idle: fetched, built, and the service answers with it"
out="$(auto 2>&1)" || { echo "$out" | tail -20; fail "update: exit $?"; }
case "$out" in *"running build $y"*) ;; *) echo "$out" | tail -20; fail "update did not end with the new build";; esac
[ "$(head_of)" = "$y" ] && [ "$(answers)" = "$y" ] && [ "$(cat "$co/build-hip/BUILD")" = "$y" ] || fail "update: checkout, service or BUILD is not Y"

echo "6. the next run of the timer: nothing happens"
out="$(auto 2>&1)" || fail "after the update: exit $?"
[ -z "$out" ] || fail "after the update said: $out"

echo "7. two updates at once: the second one leaves"
( flock 9; sleep 3 ) 9>"$co/.git/mag-lehrer-update.lock" &
sleep 0.5
printf '{"sha":"%s"}' "$x" > "$work/live/build.json"
out="$(auto 2>&1)" || fail "locked: exit $?"
case "$out" in *"another update is running"*) ;; *) fail "locked said: $out";; esac
[ "$(head_of)" = "$y" ] || fail "locked changed the checkout"
wait $!
echo "mag follows the Studio's build: passed"
