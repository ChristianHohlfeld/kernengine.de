#!/usr/bin/env bash
# The duck's installer, run for real (docs/roboter.md "Auf der Ente"):
#
#   KERN_INSTALL_TEST=disposable kern/tests/robot_install_test.sh <kern_robotd>
#
# It runs kern/tools/install_robotd.sh as the board runs it - piped into bash, as root - and so writes
# /opt/kern-robot, /etc/kern-robot.conf, /usr/local/bin/kern-duck and the service's unit: only in a system that
# may be thrown away (a container; the CI runs it in one), which is what KERN_INSTALL_TEST=disposable says. It
# leaves nothing behind and refuses to start where a duck is installed already.
#
# What is not the installer's own stands in: the site it downloads from (a folder: the daemon given here as the
# arm64 build, the Studio's page, the policy set), systemd (a systemctl that starts and stops the installed daemon
# as the unit would, on the virtual duck), the packages (dpkg says they are there), Tailscale (logged in, a name
# in a tailnet). The daemon, kern-duck and the installer are the real ones.
set -u
exe="${1:-}"
if [ -z "$exe" ] || [ ! -x "$exe" ] || [ "${KERN_INSTALL_TEST:-}" != disposable ] || [ "$(id -u)" != 0 ]; then
  echo "usage (as root, in a system that may be thrown away): KERN_INSTALL_TEST=disposable robot_install_test.sh <kern_robotd>" >&2
  exit 2
fi
for path in /opt/kern-robot /etc/kern-robot.conf /usr/local/bin/kern-duck /etc/systemd/system/kern-robotd.service /var/lib/kern-robot; do
  [ ! -e "$path" ] || { echo "robot_install_test.sh: $path is there already - this is a duck (or a test left it): not here" >&2; exit 2; }
done
exe="$(cd "$(dirname "$exe")" && pwd)/$(basename "$exe")"
kern="$(cd "$(dirname "$0")/.." && pwd)"
work="$(mktemp -d)"
fails=0
check() { if eval "$1"; then echo "ok   $2"; else echo "FAIL $2"; fails=$((fails + 1)); [ -z "${GITHUB_ACTIONS:-}" ] || echo "::error::robot install: $2"; fi; }
cleanup() {
  [ ! -f "$work/service.pid" ] || kill "$(cat "$work/service.pid")" 2>/dev/null
  pkill -x kern_robotd 2>/dev/null
  rm -rf /opt/kern-robot /etc/kern-robot.conf /usr/local/bin/kern-duck /etc/systemd/system/kern-robotd.service /etc/systemd/system/kern-robotd.service.d /var/lib/kern-robot "$work"
}
trap cleanup EXIT

# ---- the site the installer downloads from ----
site="$work/site"
mkdir -p "$site/robot" "$site/editor/microduck" "$work/bin" /etc/systemd/system
cp "$exe" "$site/robot/kern_robotd-arm64"
cp "$kern/tools/kern-duck" "$kern/tools/kern-robotd.service" "$site/robot/"
cp "$kern/tools/install_robotd.sh" "$site/robot/install.sh"
printf '<!doctype html><title>Kern Studio</title>the studio' > "$site/editor/index.html"
printf '{"sha":"test"}' > "$site/editor/build.json"
printf 'wasm' > "$site/editor/kern_lehrer.wasm"
cp "$kern"/third_party/microduck/*.onnx "$site/editor/microduck/"
printf '{"policies":[%s]}' "$(cd "$site/editor/microduck" && ls *.onnx | sed 's/.*/"&"/' | paste -sd, -)" > "$site/editor/microduck/manifest.json"
# (what else the published Studio consists of: its icons, the classes of the built-in levels, the Blueprints' compiler)
mkdir -p "$site/editor/icons" "$site/generated/compiler/llvm"
printf 'icon' > "$site/editor/icons/favicon-32.png"
printf 'classes' > "$site/generated/templates.classes.wasm"
printf 'worker' > "$site/generated/compiler/compile_worker.mjs"
printf 'llvm' > "$site/generated/compiler/llvm/llvm.core.wasm"
# robot/studio.txt, as the CI writes it: every file of the Studio with its SHA-256
studio_list() { (cd "$site" && find editor generated/templates.classes.wasm generated/compiler -type f | LC_ALL=C sort | xargs -d '\n' sha256sum) > "$site/robot/studio.txt"; }
studio_list

# ---- what stands in for the system ----
fake() { cat > "$work/bin/$1"; chmod 755 "$work/bin/$1"; }
fake curl <<EOF
#!/bin/sh
# curl [-fsSL] [--retry N] [-o FILE] URL: the site is a folder
out=""; url=""
while [ \$# -gt 0 ]; do case "\$1" in -o) out="\$2"; shift 2 ;; --retry) shift 2 ;; -*) shift ;; *) url="\$1"; shift ;; esac; done
file="$site/\${url#https://kern.test/}"
echo "\$url" >> "$work/fetched"
[ -f "\$file" ] || exit 22
if [ -n "\$out" ]; then cp "\$file" "\$out"; else cat "\$file"; fi
EOF
fake uname <<'EOF'
#!/bin/sh
[ "$1" = "-m" ] && { echo aarch64; exit 0; }
exec /usr/bin/uname "$@"
EOF
fake dpkg <<'EOF'
#!/bin/sh
exit 0
EOF
fake apt-get <<EOF
#!/bin/sh
echo "\$*" >> "$work/apt"
exit 0
EOF
fake journalctl <<'EOF'
#!/bin/sh
echo "kern_robotd: the journal's last line"
EOF
fake tailscale <<EOF
#!/bin/sh
case "\$*" in
  "status") echo "100.64.0.7  duck-test  linux  -"; exit 0 ;;
  "status --json") printf '{\n  "Self": {\n    "HostName": "duck-test",\n    "DNSName": "duck-test.tail0000.ts.net."\n  },\n  "Peer": {}\n}\n'; exit 0 ;;
  "serve status") if [ -f "$work/served" ]; then printf 'https://duck-test.tail0000.ts.net (tailnet only)\n|-- / proxy http://127.0.0.1:8080\n'; else echo "No serve config"; fi; exit 0 ;;
  serve*) echo "\$*" >> "$work/tailscale-serve"; touch "$work/served"; exit 0 ;;
esac
EOF
# systemd: the installed daemon started and stopped as the unit would - its settings from /etc/kern-robot.conf in
# its environment -, on the virtual duck (no servo bus here)
fake systemctl <<EOF
#!/bin/sh
echo "\$*" >> "$work/systemctl"
alive() { [ -f "$work/service.pid" ] && kill -0 "\$(cat "$work/service.pid")" 2>/dev/null; }
stop() { if alive; then kill "\$(cat "$work/service.pid")"; while alive; do sleep 0.1; done; fi; rm -f "$work/service.pid"; }
start() {
  alive && return 0
  [ ! -f "$work/broken" ] || return 1
  # (a drop-in that sets the service's command would be what systemd runs: here, a command that ends at once)
  ! grep -qs '^ExecStart' /etc/systemd/system/kern-robotd.service.d/*.conf || return 1
  ( set -a; . /etc/kern-robot.conf; set +a
    exec /opt/kern-robot/bin/kern_robotd --virtual --http "\$KERN_ROBOT_HTTP" --https -1 --web /opt/kern-robot/web --state /var/lib/kern-robot --policies /opt/kern-robot/policies > "$work/service.log" 2>&1 ) &
  echo \$! > "$work/service.pid"
  sleep 1
  alive
}
case "\$1" in
  daemon-reload | enable | disable) exit 0 ;;
  list-unit-files) exit 0 ;;
  stop) stop ;;
  start) start ;;
  restart) stop; start ;;
  is-active) alive ;;
  status) alive && echo "kern-robotd.service: active (running)" || echo "kern-robotd.service: failed" ;;
  *) exit 0 ;;
esac
EOF
# (the service's duck reads no gamepad of this computer: KERN_ROBOT_PAD)
export PATH="$work/bin:$PATH" KERN_SITE=https://kern.test KERN_ROBOT_PAD=none
install() { (cd "$work" && bash -s -- "$@" < "$site/robot/install.sh") > "$work/install.out" 2>&1; }
setting() { sed -n "s/^$1=//p" /etc/kern-robot.conf | tail -1; }
ducks() { pgrep -x kern_robotd | wc -l; }

# ---- a first install, with a daemon someone started by hand running beside ----
# (under the daemon's own name, as on the duck: /opt/kern-robot/bin/kern_robotd run by hand, with options of one's own)
mkdir -p /var/lib/kern-robot "$work/by-hand"
cp "$exe" "$work/by-hand/kern_robotd"
"$work/by-hand/kern_robotd" --virtual --http 0 --https -1 --state "$work/by-hand/state" --web "$kern/web" --policies "$work/none" > "$work/stray.log" 2>&1 &
stray=$!
sleep 1
check 'kill -0 $stray 2>/dev/null' "a daemon started by hand runs before the install"
install --replace
rc=$?
check '[ $rc = 0 ]' "the installer ends well (exit $rc)"
[ $rc = 0 ] || sed 's/^/    | /' "$work/install.out"
check '! kill -0 $stray 2>/dev/null && grep -q "ending a kern_robotd started by hand" "$work/install.out"' "the daemon started by hand is ended, and said"
check '[ "$(ducks)" = 1 ] && [ "$(pgrep -x kern_robotd)" = "$(cat "$work/service.pid")" ]' "one daemon has the duck: the service's ($(ducks) running)"
check '[ -x /opt/kern-robot/bin/kern_robotd ] && [ -x /usr/local/bin/kern-duck ] && grep -q "RestartPreventExitStatus=3" /etc/systemd/system/kern-robotd.service' "the daemon, kern-duck and the service's unit are in place"
check '[ -f /opt/kern-robot/web/editor/index.html ] && [ -f /opt/kern-robot/policies/velstand.onnx ] && [ ! -f /opt/kern-robot/policies/alpha_walking.onnx ]' "Kern Studio and the policy set are on the duck (the walking network for other servos is not)"
check '[ -z "$(setting KERN_ROBOT_KEY)" ] && [ "$(stat -c %a /etc/kern-robot.conf)" = 600 ] && [ "$(setting KERN_ROBOT_HTTP)" = 8080 ]' "the settings: for root only, and no key made unasked (the first device secures the duck)"
check '[ "$(setting KERN_ROBOT_ADDRESS)" = duck-test.tail0000.ts.net ] && [ "$(cat "$work/tailscale-serve")" = "serve --bg --https=443 http://127.0.0.1:8080" ]' "Tailscale on the board: Serve hands the tailnet on to the duck ($(setting KERN_ROBOT_ADDRESS))"
check 'grep -q "https://duck-test.tail0000.ts.net/" "$work/install.out" && grep -q "\.local:8080/$" "$work/install.out" && grep -q "Secure it in Kern Studio" "$work/install.out" && grep -q "runs (pid $(cat "$work/service.pid"))" "$work/install.out"' "at its end the installer says the links to open, that the duck is open in its network, and that it runs"
check '/usr/bin/curl -s --noproxy "*" --max-time 5 http://127.0.0.1:8080/robot/here | grep -q "\"duck\":true"' "the installed daemon answers, and its page knows it is a duck's"
check '/usr/bin/curl -s --noproxy "*" --max-time 5 -o /dev/null -w "%{http_code} %{redirect_url}" "http://127.0.0.1:8080/?lang=de" | grep -q "^302 http://127.0.0.1:8080/editor/?lang=de$"' "the duck's address leads to its Studio's folder, with what was asked"
check '/usr/bin/curl -sL --noproxy "*" --max-time 5 http://127.0.0.1:8080/ | grep -q "the studio"' "it serves the Kern Studio the installer put there"
# the Studio on the duck is the published one, whole: what lies beside the page is served from where the page asks
for f in editor/icons/favicon-32.png editor/kern_lehrer.wasm editor/microduck/velstand.onnx generated/templates.classes.wasm generated/compiler/llvm/llvm.core.wasm; do
  check '/usr/bin/curl -sf --noproxy "*" --max-time 5 "http://127.0.0.1:8080/$f" | cmp -s - "$site/$f"' "the duck serves $f as published"
done
check '[ "$(grep -c "/editor/index.html$" "$work/fetched")" = 1 ] && ! grep -q "Not everything of Kern Studio" "$work/install.out"' "every file of the Studio fetched once, nothing missing"
check '[ "$(grep -E "/(editor|generated)/" "$work/fetched" | tail -1)" = https://kern.test/editor/build.json ]' "build.json, which says what build the Studio's files are, comes last"
# a key for the duck (what the panel's "Secure it" does through the daemon; here by the duck's command)
check 'kern-duck key | grep -q "#key=" && setting KERN_ROBOT_KEY | grep -Eq "^[a-z2-7]{4}-[a-z2-7]{4}-[a-z2-7]{4}$"' "kern-duck key: the duck has a key, the link carries it"
key="$(setting KERN_ROBOT_KEY)"
check '! grep -q -- "$key" /proc/$(cat "$work/service.pid")/cmdline' "the key is not on the daemon's command line"

# ---- the duck's one command ----
check 'kern-duck | grep -q "runs (pid $(cat "$work/service.pid"))"' "kern-duck says that the duck runs"
before="$(cat "$work/service.pid")"
check 'kern-duck restart | grep -q "runs (pid" && [ "$(cat "$work/service.pid")" != "$before" ] && [ "$(ducks)" = 1 ]' "kern-duck restart: a new daemon, still one"
check 'kern-duck stop | grep -q "is stopped" && [ "$(ducks)" = 0 ] && kern-duck | grep -q "does NOT run"' "kern-duck stop, and kern-duck says that the duck does not run"
check 'kern-duck start | grep -q "runs (pid" && [ "$(ducks)" = 1 ]' "kern-duck start"

# ---- installed again (an update): the same key, the same link, one daemon ----
install
rc=$?
check '[ $rc = 0 ] && [ "$(setting KERN_ROBOT_KEY)" = "$key" ] && [ "$(setting KERN_ROBOT_ADDRESS)" = duck-test.tail0000.ts.net ] && [ "$(wc -l < "$work/tailscale-serve")" = 1 ] && [ "$(ducks)" = 1 ]' \
  "installed again: the key and the link stay, Serve is not set up twice, one daemon (exit $rc)"

check '[ "$(grep -c "/editor/index.html$" "$work/fetched")" = 1 ] && [ "$(grep -c "/generated/compiler/llvm/llvm.core.wasm$" "$work/fetched")" = 1 ]' "... and what the duck has with its sum is not fetched again"

# ---- an update of the Studio: a changed file comes, one that is not what the list says does not ----
printf '<!doctype html><title>Kern Studio</title>the studio, newer' > "$site/editor/index.html"
studio_list
printf 'not the published classes' > "$site/generated/templates.classes.wasm"   # (the list still has the sum of the old one)
rm -f /opt/kern-robot/web/generated/compiler/compile_worker.mjs                  # (and one file is gone from the duck)
install
rc=$?
check '[ $rc = 0 ] && grep -q "the studio, newer" /opt/kern-robot/web/editor/index.html && [ "$(cat /opt/kern-robot/web/generated/compiler/compile_worker.mjs)" = worker ]' "an update brings the changed page and what was gone from the duck (exit $rc)"
check '[ "$(cat /opt/kern-robot/web/generated/templates.classes.wasm)" = classes ] && [ ! -e /opt/kern-robot/web/generated/templates.classes.wasm.new ]' "a file that is not what the list says: the duck keeps the one it has"
rm -f /opt/kern-robot/web/generated/templates.classes.wasm
install
rc=$?
check '[ $rc = 0 ] && [ ! -e /opt/kern-robot/web/generated/templates.classes.wasm ] && grep -q "Not everything of Kern Studio reached the duck.* generated/templates.classes.wasm" "$work/install.out"' "... and where the duck has none, the installer says what is missing and still ends well (exit $rc)"
printf 'classes' > "$site/generated/templates.classes.wasm"
install
check '[ $? = 0 ] && [ "$(cat /opt/kern-robot/web/generated/templates.classes.wasm)" = classes ] && ! grep -q "Not everything of Kern Studio" "$work/install.out"' "the next update brings it"

# ---- a drop-in of another daemon: it replaced the service's command, with options this daemon does not have ----
mkdir -p /etc/systemd/system/kern-robotd.service.d
printf '[Service]\nExecStart=\nExecStart=/opt/kern-robot/bin/kern_robotd --single-rise\n' > /etc/systemd/system/kern-robotd.service.d/auto-rise.conf
printf '[Service]\nEnvironment=SOMETHING=1\n' > /etc/systemd/system/kern-robotd.service.d/other.conf
check 'kern-duck restart; [ "$(ducks)" = 0 ]' "(with such a drop-in the service does not come up)"
install
rc=$?
check '[ $rc = 0 ] && [ "$(ducks)" = 1 ] && grep -q "set aside /etc/systemd/system/kern-robotd.service.d/auto-rise.conf" "$work/install.out"' "the installer sets the drop-in aside, says so, and the duck runs (exit $rc)"
check '[ ! -e /etc/systemd/system/kern-robotd.service.d/auto-rise.conf ] && ls /var/lib/kern-robot/set-aside/auto-rise.conf.* >/dev/null 2>&1 && [ -f /etc/systemd/system/kern-robotd.service.d/other.conf ]' "... kept, not deleted; a drop-in that sets something else stays"
rm -rf /etc/systemd/system/kern-robotd.service.d
check '/opt/kern-robot/bin/kern_robotd --single-rise 2>&1 | head -1 | grep -q "unknown option --single-rise"' "an option the daemon does not have is named"

# ---- --lan: the duck in its own network only ----
install --lan
check '[ $? = 0 ] && [ -z "$(setting KERN_ROBOT_ADDRESS)" ] && ! grep -q "ts.net" "$work/install.out" && grep -q ":8080/#key=$key" "$work/install.out"' "--lan: no tailnet link, the network's with the key"

# ---- the service does not come up: the installer says so and fails ----
touch "$work/broken"
install
rc=$?
check '[ $rc = 1 ] && grep -q "kern_robotd did NOT start" "$work/install.out" && grep -q "the journal'"'"'s last line" "$work/install.out"' "a service that does not come up: said, with its last words, exit 1 (exit $rc)"
rm -f "$work/broken"

echo "$fails failures"
[ "$fails" = 0 ]
