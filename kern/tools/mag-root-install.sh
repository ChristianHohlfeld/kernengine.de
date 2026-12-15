#!/usr/bin/env bash
# What of the Kern Lehrer on mag belongs to root, installed from a commit of mag's checkout
# (docs/lehrer-mag.md): the GPU hook, the units of the service and of its update, this script itself
# and the sudoers line that lets mag-lehrer-update.sh --auto run it - and mag's protection ("Schutz"
# there, kern/tools/mag-schutz): the health gate, the Lehrer's slice, the OOM protection of the way
# in, sshd's places, earlyoom and the guard of the WLAN driver. It runs as root (sudo):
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
user="${KERN_LEHRER_USER:-chris}"
# Where the system's own files of the protection go: "" on mag (/etc, /usr/src). With a directory
# here (the test) they are put under it, and nothing of the system is run (dkms, modprobe, sshd, apt).
schutz_root="${KERN_SCHUTZ_ROOT-}"
guard="mag-wext-guard" guard_version="1.0.0"
owner=()
if [ "$(id -u)" = 0 ]; then owner=(-o root -g root); fi
show() { git -C "$checkout" show "$sha:$1"; }
tmp="$(mktemp -d)"; trap 'rm -rf "$tmp"' EXIT
install -d -m 755 "${owner[@]}" "$lib_dir"
while read -r file installed mode; do
  show "$file" > "$tmp/file"
  install -D "${owner[@]}" -m "$mode" "$tmp/file" "$installed"
done <<EOF
kern/tools/mag-exclusive.py $lib_dir/mag-exclusive.py 755
kern/tools/mag-root-install.sh $lib_dir/mag-root-install.sh 755
kern/tools/mag-lehrer.service $unit_dir/mag-lehrer.service 644
kern/tools/mag-lehrer-update.service $unit_dir/mag-lehrer-update.service 644
kern/tools/mag-lehrer-update.timer $unit_dir/mag-lehrer-update.timer 644
kern/tools/mag-gesund.sh $lib_dir/mag-gesund.sh 755
kern/tools/mag-schutz/lehrer.slice $unit_dir/lehrer.slice 644
kern/tools/mag-schutz/mag-oom-schutz.service $unit_dir/mag-oom-schutz.service 644
kern/tools/mag-schutz/mag-oom-schutz.timer $unit_dir/mag-oom-schutz.timer 644
kern/tools/mag-schutz/mag-oom-schutz.sh $lib_dir/schutz/mag-oom-schutz.sh 755
kern/tools/mag-schutz/mag-rtnl-wacht.service $unit_dir/mag-rtnl-wacht.service 644
kern/tools/mag-schutz/mag-rtnl-wacht.timer $unit_dir/mag-rtnl-wacht.timer 644
kern/tools/mag-schutz/mag-rtnl-wacht.sh $lib_dir/schutz/mag-rtnl-wacht.sh 755
kern/tools/mag-schutz/oom-schutz.conf $lib_dir/schutz/oom-schutz.conf 644
kern/tools/mag-schutz/sshd-mag-schutz.conf $lib_dir/schutz/sshd-mag-schutz.conf 644
kern/tools/mag-schutz/earlyoom.default $lib_dir/schutz/earlyoom.default 644
kern/tools/mag-schutz/wext-guard/mag_wext_guard.c $lib_dir/schutz/wext-guard/mag_wext_guard.c 644
kern/tools/mag-schutz/wext-guard/Makefile $lib_dir/schutz/wext-guard/Makefile 644
kern/tools/mag-schutz/wext-guard/dkms.conf $lib_dir/schutz/wext-guard/dkms.conf 644
EOF
# mag's protection (docs/lehrer-mag.md, "Schutz"), from what was just put under $lib_dir/schutz.
real=0
if [ "$(id -u)" = 0 ] && [ -z "$schutz_root" ]; then real=1; fi
put() { install -D "${owner[@]}" -m 644 "$1" "$schutz_root$2"; }
# The way into mag is the last the OOM killer takes: tailscaled and the gateways (the bambu gateway on
# port 4844 is a user's unit, the S23 API on 8700 the system's) get OOMScoreAdjust=-900 - a drop-in
# each, nothing else of theirs is touched - and mag-oom-schutz.timer sets it on what runs already.
# (sshd has -1000 by itself; its logins must not inherit a protection.)
put "$lib_dir/schutz/oom-schutz.conf" "$unit_dir/tailscaled.service.d/10-mag-schutz.conf"
put "$lib_dir/schutz/oom-schutz.conf" "$unit_dir/s23-api.service.d/10-mag-schutz.conf"
put "$lib_dir/schutz/oom-schutz.conf" /etc/systemd/user/bambu-gateway.service.d/10-mag-schutz.conf
put "$lib_dir/schutz/earlyoom.default" /etc/default/earlyoom
# sshd: more places for logins that have not authenticated yet. A file sshd does not accept is taken
# away again (a broken sshd_config would lock mag).
put "$lib_dir/schutz/sshd-mag-schutz.conf" /etc/ssh/sshd_config.d/10-mag-schutz.conf
if [ "$real" = 1 ]; then
  if sshd -t; then "$systemctl" reload ssh.service || echo "mag-root-install: sshd could not be reloaded (the new MaxStartups counts from its next start)" >&2
  else rm -f /etc/ssh/sshd_config.d/10-mag-schutz.conf; echo "mag-root-install: sshd does not accept 10-mag-schutz.conf: taken away again" >&2; fi
fi
# The guard of the WLAN driver (mag_wext_guard.c says why): its sources for DKMS, loaded at every
# boot, and before the driver whenever modprobe loads that.
changed=0
for file in mag_wext_guard.c Makefile dkms.conf; do
  cmp -s "$lib_dir/schutz/wext-guard/$file" "$schutz_root/usr/src/$guard-$guard_version/$file" || changed=1
  put "$lib_dir/schutz/wext-guard/$file" "/usr/src/$guard-$guard_version/$file"
done
printf 'mag_wext_guard\n' > "$tmp/load";  put "$tmp/load" /etc/modules-load.d/mag-wext-guard.conf
printf 'softdep aic8800_fdrv pre: mag_wext_guard\n' > "$tmp/softdep"; put "$tmp/softdep" /etc/modprobe.d/mag-wext-guard.conf
if [ "$real" = 1 ]; then
  # Built and installed for the kernel that runs (DKMS builds it for every later one by itself). A
  # build that fails does not stop the install: the gate then keeps a training from starting, and says so.
  if [ "$changed" = 1 ] || ! dkms status -m "$guard" -v "$guard_version" -k "$(uname -r)" 2>/dev/null | grep -q installed; then
    dkms remove -m "$guard" -v "$guard_version" --all >/dev/null 2>&1 || true
    if dkms add -m "$guard" -v "$guard_version" >/dev/null && dkms install -m "$guard" -v "$guard_version" -k "$(uname -r)" >/dev/null; then
      echo "mag-root-install: $guard $guard_version built for $(uname -r)"
    else
      echo "mag-root-install: $guard could not be built for $(uname -r) (dkms status; /var/lib/dkms/$guard/$guard_version/build/make.log)" >&2
    fi
  fi
  modprobe mag_wext_guard || echo "mag-root-install: mag_wext_guard could not be loaded: a read of /proc/net/wireless can still freeze mag's network" >&2
  # earlyoom: from Ubuntu's archive, once; without it the kernel's own OOM killer and the slice's cap remain.
  if ! command -v earlyoom >/dev/null; then
    DEBIAN_FRONTEND=noninteractive timeout 300 apt-get install -y -q -o Dpkg::Options::=--force-confold earlyoom >/dev/null 2>&1 || echo "mag-root-install: earlyoom could not be installed (apt-get install earlyoom)" >&2
  fi
  if command -v earlyoom >/dev/null; then
    "$systemctl" enable earlyoom.service >/dev/null 2>&1 || true
    "$systemctl" restart earlyoom.service || echo "mag-root-install: earlyoom did not start" >&2
  fi
fi
# The service may take the GPU (the hook) and the timer may install this (only these, by their
# root-owned paths). Checked by visudo before it is put in place.
printf '%s ALL=(root) NOPASSWD: %s take, %s enter, %s leave, %s\n' "$user" \
  "$lib_dir/mag-exclusive.py" "$lib_dir/mag-exclusive.py" "$lib_dir/mag-exclusive.py" "$lib_dir/mag-root-install.sh" > "$tmp/sudoers"
"$visudo" -cf "$tmp/sudoers" >/dev/null
install "${owner[@]}" -m 440 "$tmp/sudoers" "$sudoers"
"$systemctl" daemon-reload
# Both come back after a reboot: the service, and the timer that keeps it on the Studio's build.
"$systemctl" enable mag-lehrer.service mag-lehrer-update.timer mag-oom-schutz.timer mag-rtnl-wacht.timer
"$systemctl" start mag-lehrer-update.timer mag-oom-schutz.timer mag-rtnl-wacht.timer
if [ "$real" = 1 ]; then "$systemctl" start mag-oom-schutz.service || true; fi
echo "mag-root-install: root's files of ${sha:0:7} installed"
