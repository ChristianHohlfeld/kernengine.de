#!/usr/bin/env bash
# What keeps mag reachable while the training works (11.12.2026: mag hung - ping went on, ssh was reset):
# the training's slice and service unit, and what mag-root-install.sh puts around sshd, Tailscale and the
# gateway, the watchdog and systemd-oomd - run here with stubs for systemctl and friends, nothing of this
# machine's touched.
set -euo pipefail
here="$(cd "$(dirname "$0")/.." && pwd)"
work="$(mktemp -d)"; trap 'rm -rf "$work"' EXIT
fail() { echo "FAIL: $*" >&2; exit 1; }
tools="$here/tools"

# ---- the units
slice="$tools/mag-training.slice" svc="$tools/mag-lehrer.service"
grep -q '^MemoryHigh=' "$slice" && grep -q '^MemoryMax=' "$slice" || fail "the slice has no memory ends"
grep -q '^MemorySwapMax=0' "$slice" || fail "the training may swap"
grep -q '^CPUWeight=' "$slice" || fail "the slice has no CPU weight"
high="$(sed -n 's/^MemoryHigh=\([0-9]*\)%/\1/p' "$slice")" max="$(sed -n 's/^MemoryMax=\([0-9]*\)%/\1/p' "$slice")"
[ "$high" -lt "$max" ] && [ "$max" -le 90 ] || fail "MemoryHigh ($high) must lie under MemoryMax ($max), and mag keeps at least a tenth"
grep -q '^Slice=mag-training.slice' "$svc" || fail "the service does not run in the slice"
grep -q '^OOMScoreAdjust=[1-9]' "$svc" || fail "the OOM killer does not take the training first"
grep -q '^CPUQuota' "$svc" && fail "a CPU quota: the physics uses every core, the weights keep mag ahead"
grep -q '^Restart=always' "$svc" || fail "the service does not start again"
if command -v systemd-analyze >/dev/null; then
  mkdir -p "$work/verify"; cp "$slice" "$svc" "$work/verify/"
  sed -i 's/^User=chris/User=root/;s/^Group=chris/Group=root/' "$work/verify/mag-lehrer.service"
  out="$(cd "$work/verify" && systemd-analyze verify ./mag-training.slice ./mag-lehrer.service 2>&1 | grep -i -E 'unknown (key|section|lvalue)|failed to parse|invalid' || true)"
  [ -z "$out" ] || fail "systemd does not read the units: $out"
fi

# ---- the installer, from a commit
repo="$work/repo"; git init -q "$repo"; mkdir -p "$repo/kern/tools"
for f in mag-exclusive.py mag-root-install.sh mag-lehrer.service mag-training.slice mag-lehrer-update.service mag-lehrer-update.timer; do cp "$tools/$f" "$repo/kern/tools/"; done
git -C "$repo" add -A; git -C "$repo" -c user.email=t@t -c user.name=t commit -qm t
sha="$(git -C "$repo" rev-parse HEAD)"
# a gateway on port 4844 whose unit is mag-gateway.service, a process that is on no port: not protected
mkdir -p "$work/proc/4242" "$work/proc/4343"
echo "0::/system.slice/mag-gateway.service" > "$work/proc/4242/cgroup"
echo "0::/system.slice/not-listening.service" > "$work/proc/4343/cgroup"
printf '%s\n' '#!/bin/sh' 'case "$*" in *4844*) echo "LISTEN 0 4096 100.1.1.1:4844 0.0.0.0:* users:((\"gw\",pid=4242,fd=3))";; esac' > "$work/ss"
chmod +x "$work/ss"
printf '%s\n' '#!/bin/sh' 'echo "$*" >> '"$work/systemctl.log" 'case "$1 $2" in "cat not-installed.service") exit 1;; esac' 'exit 0' > "$work/systemctl"
chmod +x "$work/systemctl"
mkdir -p "$work/units"
run_install() {
  KERN_LEHRER_UNIT_DIR="$work/units" KERN_LEHRER_LIB_DIR="$work/lib" KERN_LEHRER_SUDOERS="$work/sudoers" \
  KERN_LEHRER_SYSTEMCTL="$work/systemctl" KERN_LEHRER_VISUDO=true KERN_LEHRER_USER="$(id -un)" \
  KERN_LEHRER_SYSTEMD_CONF_DIR="$work/conf" KERN_LEHRER_SYSCTL_DIR="$work/sysctl" KERN_LEHRER_MODULES_DIR="$work/modules" \
  KERN_LEHRER_WATCHDOG_DEV="$work/watchdog" KERN_LEHRER_SS="$work/ss" KERN_LEHRER_PROC="$work/proc" \
  KERN_LEHRER_MODPROBE=true KERN_LEHRER_SYSCTL=true bash "$tools/mag-root-install.sh" "$repo" "$sha" > "$work/install.log"
}
run_install || { cat "$work/install.log"; fail "the installer"; }
[ -f "$work/units/mag-training.slice" ] || fail "the slice is not installed"
for unit in ssh.service sshd.service tailscaled.service mag-gateway.service; do
  d="$work/units/$unit.d/10-mag-schutz.conf"
  [ -f "$d" ] || fail "$unit is not protected"
  grep -q '^OOMScoreAdjust=-900' "$d" || fail "$unit: the OOM killer takes it before the training"
  grep -q '^CPUWeight=' "$d" || fail "$unit: no CPU weight"
done
[ ! -e "$work/units/not-listening.service.d" ] || fail "a unit that listens on no gateway port is protected"
grep -q '^RuntimeWatchdogSec=' "$work/conf/10-mag-watchdog.conf" || fail "no watchdog"
grep -q '^kernel.panic' "$work/sysctl/90-mag-schutz.conf" || fail "no restart after a panic"
grep -qx softdog "$work/modules/mag-softdog.conf" || fail "no softdog on a machine without a hardware watchdog"
grep -q 'enable --now systemd-oomd.service' "$work/systemctl.log" || fail "systemd-oomd is not enabled"
grep -qx 'daemon-reexec' "$work/systemctl.log" || fail "the watchdog is not read (daemon-reexec)"
# a machine with a hardware watchdog keeps it: no softdog
rm -rf "$work/modules"; : > "$work/watchdog"
run_install || fail "the installer, again"
[ ! -e "$work/modules/mag-softdog.conf" ] || fail "softdog next to a hardware watchdog"
# again: the same files, nothing doubled
a="$(find "$work/units" -type f | wc -l)"; run_install || fail "the installer, a third time"
[ "$a" = "$(find "$work/units" -type f | wc -l)" ] || fail "the installer is not idempotent"
echo "mag_schutz_test: ok"
