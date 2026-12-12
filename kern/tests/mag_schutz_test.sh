#!/usr/bin/env bash
# mag's protection (docs/lehrer-mag.md, "Schutz"), what of it runs without mag: the gate
# (kern/tools/mag-gesund.sh) on made-up machines - each state mag was in on 11. and 12.12.2026 keeps
# a training from starting - and the OOM protection's script on a made-up cgroup tree. Run from the
# repository:
#   kern/tests/mag_schutz_test.sh
set -euo pipefail
repo="$(cd "$(dirname "$0")/../.." && pwd)"
work="$(mktemp -d)"; trap 'rm -rf "$work"' EXIT
fail() { echo "FAILED: $*" >&2; exit 1; }
gate="$repo/kern/tools/mag-gesund.sh"
# A machine: uptime s, tainted, available GiB, PSI some avg10, load, CPUs; the WLAN driver and its guard.
machine() {
  local root="$work/m"; rm -rf "$root"; mkdir -p "$root/proc/sys/kernel" "$root/proc/pressure" "$root/sys/module"
  echo "$1.00 0.00" > "$root/proc/uptime"; echo "$2" > "$root/proc/sys/kernel/tainted"
  printf 'MemTotal: 462184488 kB\nMemAvailable: %d kB\n' $(( $3 * 1048576 )) > "$root/proc/meminfo"
  printf 'some avg10=%s avg60=0.00 avg300=0.00 total=1\nfull avg10=0.00 avg60=0.00 avg300=0.00 total=1\n' "$4" > "$root/proc/pressure/memory"
  echo "$5 0.00 0.00 1/100 1" > "$root/proc/loadavg"
  for _ in $(seq 1 "$6"); do echo "processor : 0"; done > "$root/proc/cpuinfo"
  [ "${7:-}" = driver ] && mkdir "$root/sys/module/aic8800_fdrv"
  [ "${8:-}" = guard ] && mkdir "$root/sys/module/mag_wext_guard"
  echo "$root"
}
# (no ssh and no network question here: KERN_GESUND_SSH and KERN_GESUND_IP empty - they have cases of their own)
ask() { KERN_GESUND_ROOT="$1" KERN_GESUND_SSH="${SSH-}" KERN_GESUND_IP="${IP-}" "$gate" "${2:-start}"; }
says() { local want="$1" out code; shift; set +e; out="$("$@" 2>&1)"; code=$?; set -e
  [ "$code" = 1 ] || fail "expected a no ($want), got exit $code: $out"
  case "$out" in *"$want"*) ;; *) fail "expected '$want', it said: $out";; esac; }

echo "1. a mag that is well: yes"
ask "$(machine 3600 12288 430 0.00 0.30 56 driver guard)" >/dev/null || fail "a well mag was refused"
echo "2. two minutes after a boot (12.12.2026, 13:15): no - for a training and for the update"
says "booted 120 s ago" ask "$(machine 120 12288 430 0.00 0.30 56 driver guard)"
says "booted 120 s ago" ask "$(machine 120 12288 430 0.00 0.30 56 driver guard)" update
echo "3. the kernel died in a driver (11.12. 23:21:51, 12.12. 13:23:04: tainted with D): no"
says "needs a reboot" ask "$(machine 3600 $(( 12288 | 128 )) 430 0.00 0.30 56 driver guard)"
echo "4. the WLAN driver without its guard: no; no such driver: yes"
says "without its guard" ask "$(machine 3600 12288 430 0.00 0.30 56 driver)"
ask "$(machine 3600 0 430 0.00 0.30 56)" >/dev/null || fail "a mag without the driver was refused"
echo "5. little RAM, or memory under pressure: no"
says "only 20 GiB" ask "$(machine 3600 0 20 0.00 0.30 56)"
says "under pressure" ask "$(machine 3600 0 430 23.50 0.30 56)"
echo "6. a busy mag: no training starts, the update may run (the training itself is its load)"
says "the load is 40" ask "$(machine 3600 0 430 0.00 40.10 56)"
ask "$(machine 3600 0 430 0.00 40.10 56)" update >/dev/null || fail "the update was refused for the load"
echo "7. the kernel does not answer about its network devices (the lock is held): no"
printf '#!/bin/sh\nsleep 30\n' > "$work/ip"; chmod +x "$work/ip"
IP="$work/ip" says "does not answer about its network devices" ask "$(machine 3600 0 430 0.00 0.30 56)"
echo "8. sshd does not greet (11./12.12.: 'past MaxStartups', banner timeouts): no; it greets: yes"
python3 - "$work/port" <<'PY' &
import socket, sys, time
mute, greets = socket.socket(), socket.socket()
for s in (mute, greets): s.bind(("127.0.0.1", 0)); s.listen(8)
open(sys.argv[1], "w").write("%d %d\n" % (mute.getsockname()[1], greets.getsockname()[1]))
greets.settimeout(0.2)
end = time.time() + 60
while time.time() < end:
    try: c, _ = greets.accept(); c.sendall(b"SSH-2.0-test\r\n"); c.close()
    except OSError: pass
PY
server=$!; trap 'kill $server 2>/dev/null || true; rm -rf "$work"' EXIT
for _ in $(seq 1 50); do [ -s "$work/port" ] && break; sleep 0.1; done
read -r mute greets < "$work/port"
SSH="127.0.0.1 $mute" says "does not greet" ask "$(machine 3600 0 430 0.00 0.30 56)"
SSH="127.0.0.1 $greets" ask "$(machine 3600 0 430 0.00 0.30 56)" >/dev/null || fail "an sshd that greets was refused"

echo "9. the OOM protection: every process of the units that are the way in gets -900, nothing else is written"
cg="$work/cgroup" pr="$work/procfs"
mkdir -p "$cg/system.slice/tailscaled.service" "$cg/system.slice/ssh.service" "$cg/user.slice/user-1000.slice/user@1000.service/app.slice/bambu-gateway.service"
for pid in 11 12 21 31; do mkdir -p "$pr/$pid"; done
echo 0 > "$pr/11/oom_score_adj"; echo -1000 > "$pr/12/oom_score_adj"; echo 200 > "$pr/21/oom_score_adj"; echo 0 > "$pr/31/oom_score_adj"
printf '11\n12\n' > "$cg/system.slice/tailscaled.service/cgroup.procs"
echo 21 > "$cg/user.slice/user-1000.slice/user@1000.service/app.slice/bambu-gateway.service/cgroup.procs"
echo 31 > "$cg/system.slice/ssh.service/cgroup.procs"
KERN_SCHUTZ_CGROUP="$cg" KERN_SCHUTZ_PROC="$pr" "$repo/kern/tools/mag-schutz/mag-oom-schutz.sh" >/dev/null
[ "$(cat "$pr/11/oom_score_adj") $(cat "$pr/12/oom_score_adj") $(cat "$pr/21/oom_score_adj") $(cat "$pr/31/oom_score_adj")" = "-900 -1000 -900 0" ] ||
  fail "oom: $(cat "$pr"/*/oom_score_adj | tr '\n' ' ')"
echo "10. the watchdog: a network lock that hangs is said once, after two runs in a row, and written down; it does not restart mag unless told to"
ws="$work/wacht"; mkdir -p "$ws/proc/sys/kernel"; echo 12288 > "$ws/proc/sys/kernel/tainted"
printf '#!/bin/sh\nexit 0\n' > "$work/ip-ok"; chmod +x "$work/ip-ok"
printf '#!/bin/sh\necho "$*" >> "%s/said"\n' "$work" > "$work/say"; printf '#!/bin/sh\necho reboot >> "%s/rebooted"\n' "$work" > "$work/reboot"; chmod +x "$work/say" "$work/reboot"
wacht() { KERN_WACHT_ROOT="$ws" KERN_WACHT_STATE="$ws/state" KERN_WACHT_IP="$1" KERN_WACHT_SAY="$work/say" KERN_WACHT_REBOOT="$work/reboot" KERN_WACHT_AKTION="${2:-melden}" "$repo/kern/tools/mag-schutz/mag-rtnl-wacht.sh"; }
wacht "$work/ip-ok"; [ ! -e "$work/said" ] || fail "watchdog: a well mag was reported"
wacht "$work/ip"; [ ! -e "$work/said" ] && [ ! -e "$ws/state/rtnl-haengt" ] || fail "watchdog: one slow answer was taken for the lock"
wacht "$work/ip"; grep -q "rtnl) hangs" "$work/said" && [ -s "$ws/state/rtnl-haengt" ] || fail "watchdog: the hanging lock was not reported"
wacht "$work/ip"; [ "$(grep -c "rtnl) hangs" "$work/said")" = 1 ] || fail "watchdog: reported more than once"
[ ! -e "$work/rebooted" ] || fail "watchdog: it restarted mag without being told to"
says "network lock hanging" env KERN_GESUND_ROOT="$(machine 3600 0 430 0.00 0.30 56)" KERN_WACHT_STATE="/../wacht/state" KERN_GESUND_SSH="" KERN_GESUND_IP="" "$gate" start
wacht "$work/ip-ok"; [ ! -e "$ws/state/rtnl-haengt" ] && grep -q "well again" "$work/said" || fail "watchdog: recovery was not noticed"
rm -f "$work/said"; wacht "$work/ip" neustart; wacht "$work/ip" neustart; [ "$(cat "$work/rebooted")" = reboot ] || fail "watchdog: told to restart, it did not"
echo 12416 > "$ws/proc/sys/kernel/tainted"; rm -rf "$ws/state" "$work/said"
wacht "$work/ip-ok"; wacht "$work/ip-ok"; [ "$(grep -c "died in a driver" "$work/said")" = 1 ] || fail "watchdog: a kernel that died in a driver was not reported once"
echo "ok"
