#!/usr/bin/env bash
# Gives the processes of the units that are the way into mag an oom_score_adj of -900 (root; the
# timer mag-oom-schutz.timer, every minute; docs/lehrer-mag.md, "Schutz"). The system's units have it
# from their drop-in (OOMScoreAdjust=-900) as they start; this is for the ones that run already and
# for a user's unit (the bambu gateway, port 4844): a user's service manager cannot lower the value
# below its own (100), so the drop-in alone does nothing there. Only that one number of each process
# is written; no unit is started, stopped or changed. Not sshd: it protects itself (-1000) and gives
# its logins the unit's value back - a drop-in or this script there would make every shell, and
# whatever is started from one, as hard to kill as the way in.
#   mag-oom-schutz.sh [unit ...]     default: the units below; a unit that does not run is skipped
set -uo pipefail
cgroup="${KERN_SCHUTZ_CGROUP:-/sys/fs/cgroup}"
proc="${KERN_SCHUTZ_PROC:-/proc}"
adj=-900
if [ "$#" -gt 0 ]; then units=("$@"); else units=(tailscaled.service s23-api.service bambu-gateway.service); fi
for unit in "${units[@]}"; do
  # (a system unit under system.slice, a user's under user@<uid>.service/app.slice)
  while IFS= read -r procs; do
    while IFS= read -r pid; do
      [ -n "$pid" ] || continue
      now="$(cat "$proc/$pid/oom_score_adj" 2>/dev/null || true)"
      if [ -n "$now" ] && [ "$now" -gt "$adj" ]; then
        if echo "$adj" > "$proc/$pid/oom_score_adj" 2>/dev/null; then echo "mag-oom-schutz: $unit pid $pid: oom_score_adj $now -> $adj"; fi
      fi
    done < "$procs"
  done < <(find "$cgroup" -type f -path "*/$unit/cgroup.procs" 2>/dev/null)
done
exit 0
