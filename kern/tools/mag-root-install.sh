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
kern/tools/mag-lehrer-update.service $unit_dir/mag-lehrer-update.service 644
kern/tools/mag-lehrer-update.timer $unit_dir/mag-lehrer-update.timer 644
EOF
# The service may take the GPU (the hook) and the timer may install this (only these, by their
# root-owned paths). Checked by visudo before it is put in place.
printf '%s ALL=(root) NOPASSWD: %s take, %s enter, %s leave, %s\n' "$user" \
  "$lib_dir/mag-exclusive.py" "$lib_dir/mag-exclusive.py" "$lib_dir/mag-exclusive.py" "$lib_dir/mag-root-install.sh" > "$tmp/sudoers"
"$visudo" -cf "$tmp/sudoers" >/dev/null
install "${owner[@]}" -m 440 "$tmp/sudoers" "$sudoers"
"$systemctl" daemon-reload
# Both come back after a reboot: the service, and the timer that keeps it on the Studio's build.
"$systemctl" enable mag-lehrer.service mag-lehrer-update.timer
"$systemctl" start mag-lehrer-update.timer
echo "mag-root-install: root's files of ${sha:0:7} installed"
