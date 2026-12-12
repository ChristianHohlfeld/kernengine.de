#!/usr/bin/env bash
# Is mag well enough for the Lehrer's work? (docs/lehrer-mag.md, "Schutz".) Asked before a training
# starts (lehrer_remote.py --gate: "start") and before the timer's update fetches and builds
# (mag-lehrer-update.service, ExecCondition: "update"). Exit 0: yes. Exit 1: no, and why, in one line
# - the training tries again a minute later, the timer five minutes later. Nothing is changed here.
#   mag-gesund.sh start    before a training: every check below
#   mag-gesund.sh update   before an update: the same without the load (a training may be running)
# 11. and 12.12.2026: mag's kernel died twice in its WLAN driver (aic8800_fdrv) and kept the network
# lock; no new ssh login got through for hours, and after the reset the full training started by
# itself two minutes after the boot. What is looked at, each with the number it must hold:
#   - the boot is KERN_GESUND_UPTIME seconds ago (600): mag's own services have come up first
#   - the kernel has not died in a driver since (tainted, bit 7 "D"): after that mag needs a reboot
#   - the kernel answers a question about its network devices within five seconds (the lock is free)
#   - the WLAN driver that dies on such questions is loaded only with its guard (mag_wext_guard)
#   - sshd greets a connection within five seconds (a new login gets through)
#   - KERN_GESUND_RAM_GIB of RAM are available (32), and memory is not under pressure (PSI some avg10 < 10 %)
#   - "start" only: the load of the last minute is under KERN_GESUND_LOAD of the CPUs (50 %)
# The files and commands it reads can be put elsewhere for the test (KERN_GESUND_ROOT, KERN_GESUND_SSH,
# KERN_GESUND_IP).
set -uo pipefail
mode="${1:-start}"
case "$mode" in start|update) ;; *) echo "usage: mag-gesund.sh start|update" >&2; exit 2;; esac
root="${KERN_GESUND_ROOT:-}"
no() { echo "mag-gesund: $*"; exit 1; }

up="$(cut -d. -f1 "$root/proc/uptime" 2>/dev/null || echo 0)"
need="${KERN_GESUND_UPTIME:-600}"
[ "$up" -ge "$need" ] || no "mag booted $up s ago; the Lehrer waits until $need s after a boot"

tainted="$(cat "$root/proc/sys/kernel/tainted" 2>/dev/null || echo 0)"
[ $(( tainted & 128 )) -eq 0 ] || no "the kernel died in a driver since the boot (tainted $tainted, bit D; journalctl -k | grep -B2 -A40 Oops): mag needs a reboot before it trains"

[ ! -e "$root${KERN_WACHT_STATE:-/var/lib/mag-schutz}/rtnl-haengt" ] || no "the watchdog found the kernel's network lock hanging ($(head -1 "$root${KERN_WACHT_STATE:-/var/lib/mag-schutz}/rtnl-haengt")): mag needs a reboot"

if [ -e "$root/sys/module/aic8800_fdrv" ] && [ ! -e "$root/sys/module/mag_wext_guard" ]; then
  no "the WLAN driver aic8800_fdrv is loaded without its guard (sudo modprobe mag_wext_guard): a read of /proc/net/wireless would freeze mag's network"
fi

if [ -n "${KERN_GESUND_IP-ip}" ]; then
  timeout 5 "${KERN_GESUND_IP-ip}" -o link show lo >/dev/null 2>&1 || no "the kernel does not answer about its network devices within 5 s (the network lock is held: a reboot)"
fi

ssh="${KERN_GESUND_SSH-127.0.0.1 22}"
if [ -n "$ssh" ]; then
  # shellcheck disable=SC2086
  set -- $ssh
  # shellcheck disable=SC2016
  greeting="$(timeout 5 bash -c 'exec 3<>"/dev/tcp/$0/$1" && IFS= read -r -t 4 -u 3 line && printf %s "$line"' "$1" "$2" 2>/dev/null || true)"
  case "$greeting" in SSH-*) ;; *) no "sshd on $1:$2 does not greet a new connection within 5 s";; esac
fi

available="$(awk '/^MemAvailable:/ {print int($2/1048576)}' "$root/proc/meminfo" 2>/dev/null || echo 0)"
need="${KERN_GESUND_RAM_GIB:-32}"
[ "${available:-0}" -ge "$need" ] || no "only ${available:-0} GiB of RAM are available; the Lehrer waits for $need GiB"
pressure="$(awk '/^some/ {sub("avg10=","",$2); print int($2)}' "$root/proc/pressure/memory" 2>/dev/null || echo 0)"
[ "${pressure:-0}" -lt 10 ] || no "memory is under pressure (PSI some avg10 ${pressure} %)"

if [ "$mode" = start ]; then
  cpus="$(grep -c '^processor' "$root/proc/cpuinfo" 2>/dev/null || echo 1)"; [ "$cpus" -ge 1 ] || cpus=1
  load="$(awk '{print int($1*100)}' "$root/proc/loadavg" 2>/dev/null || echo 0)"
  share="${KERN_GESUND_LOAD:-50}"
  [ "$load" -lt $(( cpus * share )) ] || no "the load is $(( load / 100 )) on $cpus CPUs; a training starts under $share % of them"
fi
echo "mag-gesund: mag is well ($mode: up $up s, $available GiB available)"
