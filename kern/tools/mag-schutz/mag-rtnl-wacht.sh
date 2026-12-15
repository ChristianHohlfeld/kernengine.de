#!/usr/bin/env bash
# mag's watchdog for the kernel's network lock (rtnl; root, mag-rtnl-wacht.timer, every minute;
# docs/lehrer-mag.md, "Schutz"). 11./12.12.2026: the kernel died in the WLAN driver while it held
# that lock, and nobody noticed for hours - mag looked alive, but no new ssh login got through.
# The guard (mag_wext_guard) keeps that from happening; this is for the day something else takes
# the lock and dies: it is noticed within two minutes, said everywhere, and written down.
# What it looks at: does the kernel answer a question about its network devices within 5 s (two
# runs in a row do not: the lock hangs), and has the kernel died in a driver (tainted, bit D)?
# What it does then, once for each event:
#   - says it at the highest priority (journal, every terminal that is open, the console)
#   - writes $state/rtnl-haengt with the time and the kernel's last Oops (mag-gesund.sh keeps the
#     Lehrer from starting a training or an update on such a mag by itself)
#   - KERN_WACHT_AKTION=neustart in /etc/default/mag-rtnl-wacht only: restarts mag (a hanging rtnl
#     is not given back by anything else). Not set on mag: a reboot is Chris's to decide.
# It never touches the WLAN, its driver or the access point.
set -uo pipefail
[ -r /etc/default/mag-rtnl-wacht ] && [ -z "${KERN_WACHT_ROOT:-}" ] && . /etc/default/mag-rtnl-wacht
root="${KERN_WACHT_ROOT:-}"
state="${KERN_WACHT_STATE:-/var/lib/mag-schutz}"
ip="${KERN_WACHT_IP-ip}"
say="${KERN_WACHT_SAY:-logger -p kern.emerg -t mag-rtnl-wacht}"
action="${KERN_WACHT_AKTION:-melden}"
mkdir -p "$state"
hangs=0 died=0
timeout 5 "$ip" -o link show lo >/dev/null 2>&1 || hangs=1
tainted="$(cat "$root/proc/sys/kernel/tainted" 2>/dev/null || echo 0)"
[ $(( tainted & 128 )) -eq 0 ] || died=1
if [ "$hangs" = 0 ] && [ "$died" = 0 ]; then
  if [ -e "$state/rtnl-haengt" ] || [ -e "$state/rtnl-einmal" ]; then rm -f "$state/rtnl-haengt" "$state/rtnl-einmal" "$state/kernel-gestorben"; $say "mag is well again: the kernel answers about its network devices"; fi
  exit 0
fi
if [ "$died" = 1 ] && [ ! -e "$state/kernel-gestorben" ]; then
  date '+%F %T' > "$state/kernel-gestorben"
  $say "mag's kernel died in a driver (tainted $tainted): journalctl -k | grep -B2 -A40 Oops. If it held the network lock, new logins will hang; mag needs a reboot."
fi
[ "$hangs" = 1 ] || exit 0
# Once is a busy moment; twice in a row is the lock.
if [ ! -e "$state/rtnl-einmal" ]; then date '+%F %T' > "$state/rtnl-einmal"; exit 0; fi
if [ ! -e "$state/rtnl-haengt" ]; then
  { echo "rtnl hangs since $(cat "$state/rtnl-einmal") (noticed $(date '+%F %T')); kernel tainted $tainted"
    journalctl -k --no-pager 2>/dev/null | grep -A12 "Oops:" | tail -30; } > "$state/rtnl-haengt" 2>/dev/null
  $say "mag's network lock (rtnl) hangs since $(cat "$state/rtnl-einmal"): no new ssh login, no DNS, no network change will get through. Open connections go on. Only a reboot gives it back ($state/rtnl-haengt)."
  if [ "$action" = neustart ]; then
    $say "restarting mag in one minute (KERN_WACHT_AKTION=neustart)"
    ${KERN_WACHT_REBOOT:-systemd-run --on-active=60 systemctl reboot --force}
  fi
fi
exit 0
