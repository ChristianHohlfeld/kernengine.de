#!/usr/bin/env bash
# What of the Kern Lehrer on mag belongs to root, installed from a commit of mag's checkout
# (docs/lehrer-mag.md): the GPU hook, the units of the service and of its update, this script itself
# and the sudoers line that lets mag-lehrer-update.sh --auto run it. It runs as root (sudo):
#   mag-root-install.sh <checkout> <commit>
# by hand once (mag-lehrer-update.sh without --auto), and after that by the update's timer whenever a
# release changes one of these files - so mag follows the Studio by itself, a reboot included (the
# service and the timer are enabled). The files come from the commit's objects (git show), not from
# the working tree. Chris has sudo on mag; this gives the timer nothing he could not do himself.
set -euo pipefail
checkout="${1:?checkout}" sha="${2:?commit}"
[[ "$sha" =~ ^[a-f0-9]{40}$ ]] || { echo "mag-root-install: not a commit: $sha" >&2; exit 2; }
unit_dir="${KERN_LEHRER_UNIT_DIR:-/etc/systemd/system}"
lib_dir="${KERN_LEHRER_LIB_DIR:-/usr/local/lib/kern-lehrer}"
sudoers="${KERN_LEHRER_SUDOERS:-/etc/sudoers.d/kern-lehrer}"
systemctl="${KERN_LEHRER_SYSTEMCTL:-systemctl}"
visudo="${KERN_LEHRER_VISUDO:-visudo}"
conf_dir="${KERN_LEHRER_SYSTEMD_CONF_DIR:-/etc/systemd/system.conf.d}"
sysctl_dir="${KERN_LEHRER_SYSCTL_DIR:-/etc/sysctl.d}"
modules_dir="${KERN_LEHRER_MODULES_DIR:-/etc/modules-load.d}"
watchdog_dev="${KERN_LEHRER_WATCHDOG_DEV:-/dev/watchdog}"
proc_dir="${KERN_LEHRER_PROC:-/proc}"
ss_cmd="${KERN_LEHRER_SS:-ss}"
protect_ports="${KERN_LEHRER_PROTECT_PORTS:-4844 8700}"   # mag's gateway (11.12.2026)
user="${KERN_LEHRER_USER:-chris}"
owner=()
if [ "$(id -u)" = 0 ]; then owner=(-o root -g root); fi
show() { git -C "$checkout" show "$sha:$1"; }
tmp="$(mktemp -d)"; trap 'rm -rf "$tmp"' EXIT
install -d -m 755 "${owner[@]}" "$lib_dir"
while read -r file installed mode; do
  show "$file" > "$tmp/file"
  install "${owner[@]}" -m "$mode" "$tmp/file" "$installed"
done <<EOF
kern/tools/mag-exclusive.py $lib_dir/mag-exclusive.py 755
kern/tools/mag-root-install.sh $lib_dir/mag-root-install.sh 755
kern/tools/mag-lehrer.service $unit_dir/mag-lehrer.service 644
kern/tools/mag-training.slice $unit_dir/mag-training.slice 644
kern/tools/mag-lehrer-update.service $unit_dir/mag-lehrer-update.service 644
kern/tools/mag-lehrer-update.timer $unit_dir/mag-lehrer-update.timer 644
EOF
# The service may take the GPU (the hook) and the timer may install this (only these, by their
# root-owned paths). Checked by visudo before it is put in place.
printf '%s ALL=(root) NOPASSWD: %s take, %s enter, %s leave, %s\n' "$user" \
  "$lib_dir/mag-exclusive.py" "$lib_dir/mag-exclusive.py" "$lib_dir/mag-exclusive.py" "$lib_dir/mag-root-install.sh" > "$tmp/sudoers"
"$visudo" -cf "$tmp/sudoers" >/dev/null
install "${owner[@]}" -m 440 "$tmp/sudoers" "$sudoers"

# ---- Protection (docs/lehrer-mag.md "Schutz"): what keeps mag reachable whatever the training does.
# 1. What mag needs to be reached - sshd, Tailscale, whatever listens on the gateway's ports - is the last
#    the OOM killer takes and gets CPU and disk first. (Only units that exist; the ports' units as they
#    are found now: a gateway that is down is protected when this runs again.)
protected=(ssh.service sshd.service tailscaled.service)
for port in $protect_ports; do
  for pid in $("$ss_cmd" -Htlnp "sport = :$port" 2>/dev/null | grep -o 'pid=[0-9]*' | cut -d= -f2 | sort -u); do
    unit="$(sed -n 's|.*/\([^/]*\.service\)$|\1|p' "$proc_dir/$pid/cgroup" 2>/dev/null | head -1)"
    [ -z "$unit" ] || protected+=("$unit")
  done
done
for unit in $(printf '%s\n' "${protected[@]}" | sort -u); do
  "$systemctl" cat "$unit" >/dev/null 2>&1 || continue
  install -d -m 755 "${owner[@]}" "$unit_dir/$unit.d"
  printf '%s\n' '# From kern/tools/mag-root-install.sh: mag stays reachable while the training works.' '[Service]' \
    'OOMScoreAdjust=-900' 'CPUWeight=500' 'IOWeight=500' 'ManagedOOMPreference=omit' > "$tmp/dropin"
  install "${owner[@]}" -m 644 "$tmp/dropin" "$unit_dir/$unit.d/10-mag-schutz.conf"
  echo "mag-root-install: $unit protected"
done
# 2. A machine whose systemd stops answering (a thrashing mag) is restarted by the watchdog - the
#    hardware's if it has one, else the kernel's softdog - and one whose kernel panics restarts itself.
install -d -m 755 "${owner[@]}" "$conf_dir" "$sysctl_dir" "$modules_dir"
printf '%s\n' '[Manager]' 'RuntimeWatchdogSec=60s' 'RebootWatchdogSec=10min' > "$tmp/watchdog"
install "${owner[@]}" -m 644 "$tmp/watchdog" "$conf_dir/10-mag-watchdog.conf"
printf '%s\n' 'kernel.panic = 30' > "$tmp/sysctl"
install "${owner[@]}" -m 644 "$tmp/sysctl" "$sysctl_dir/90-mag-schutz.conf"
if [ ! -e "$watchdog_dev" ]; then
  printf '%s\n' softdog > "$tmp/softdog"
  install "${owner[@]}" -m 644 "$tmp/softdog" "$modules_dir/mag-softdog.conf"
  ${KERN_LEHRER_MODPROBE:-modprobe} softdog 2>/dev/null || true
fi
${KERN_LEHRER_SYSCTL:-sysctl} -q -p "$sysctl_dir/90-mag-schutz.conf" 2>/dev/null || true
# 3. systemd-oomd ends the training's cgroup when memory pressure holds (mag-training.slice).
if "$systemctl" cat systemd-oomd.service >/dev/null 2>&1; then "$systemctl" enable --now systemd-oomd.service || true; fi
"$systemctl" daemon-reload
"$systemctl" daemon-reexec
# Both come back after a reboot: the service, and the timer that keeps it on the Studio's build.
"$systemctl" enable mag-lehrer.service mag-lehrer-update.timer
"$systemctl" start mag-lehrer-update.timer
echo "mag-root-install: root's files of ${sha:0:7} installed"
