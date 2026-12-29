#!/usr/bin/env bash
# mag reports how it trains, to the repository: branch mag/bericht, one file bericht.txt
# (docs/lehrer-mag.md "Bericht"). mag-lehrer-update.sh --auto calls it as it ends, every five
# minutes; a report goes out at most every ten (KERN_BERICHT_EVERY seconds). So the state of mag can be
# read from anywhere the repository can - without a way into mag: the service, its training's last
# rounds, the GPUs, what the updater last said.
#   mag-bericht.sh <checkout>
# The repository is public: the report holds the training's numbers and states, nothing of mag's
# network, its users or its files beyond the Lehrer's own. It never fails its caller: whatever does
# not work is left out, or the report is not sent.
# Before it, the networks: every 500th round of a training is checked and goes to a branch of its own,
# netz/<task>-<run>-<round> (mag_netz.py; docs/lehrer-mag.md, "Netz-Prüfung").
set -uo pipefail
here="${1:?checkout}"
out="$here/build-hip"
every="${KERN_BERICHT_EVERY:-600}"
service_url="${KERN_LEHRER_URL:-http://127.0.0.1:8799}"
jobs_dir="${KERN_LEHRER_JOBS:-/var/lib/kern-lehrer/jobs}"
stamp="$out/.bericht"
branch="mag/bericht"
mkdir -p "$out" 2>/dev/null || exit 0
ask() { curl -fsS --max-time 10 -H 'X-Kern-Lehrer: 1' "$service_url$1" 2>/dev/null || true; }

# The networks of its trainings, each kept round checked and sent (mag_netz.py; its own pace: the report's ten
# minutes do not hold it).
python3 -I "$here/kern/tools/mag_netz.py" "$here" || true
# (the updater's own log stays short)
if [ -f "$out/update.log" ] && [ "$(wc -l < "$out/update.log")" -gt 2000 ]; then
  tail -n 500 "$out/update.log" > "$out/update.log.new" 2>/dev/null && mv "$out/update.log.new" "$out/update.log"
fi
now="$(date +%s)"
last="$(cat "$stamp" 2>/dev/null || echo 0)"
[ $((now - last)) -ge "$every" ] || exit 0
report="$(mktemp)"
trap 'rm -f "$report" "$report.index"' EXIT
{
  echo "Bericht von mag, $(date -u '+%Y-%m-%d %H:%M:%S UTC')"
  echo "Checkout: $(git -C "$here" rev-parse HEAD 2>/dev/null)"
  echo "Trainer gebaut: $(cat "$out/BUILD" 2>/dev/null)"
  echo
  echo "== Dienst (/v1/info)"
  ask /v1/info
  echo
  echo "== Aktueller Lauf (/v1/current, ohne das Netz)"
  ask /v1/current | python3 -c '
import json, sys
try:
    j = json.load(sys.stdin)
except Exception:
    sys.exit(0)
keep = ("id", "state", "message", "stats", "networkIteration", "workers", "gpus", "total", "envs",
        "taskKind", "build", "interrupted", "created")
print(json.dumps({k: j.get(k) for k in keep}, ensure_ascii=False, indent=1))
config = j.get("config") or {}
print(json.dumps({k: v for k, v in config.items() if k != "onnx"}, ensure_ascii=False))' 2>/dev/null
  echo
  echo "== GPUs"
  # rocm-smi where the build's ROCm, the PATH or /opt/rocm has it; else what the kernel says (sysfs).
  gpus=""
  for smi in "$(dirname "$(cat "$out/.hipcc" 2>/dev/null || echo /opt/rocm/bin/hipcc)")/rocm-smi" "$(command -v rocm-smi 2>/dev/null)" /opt/rocm/bin/rocm-smi; do
    [ -n "$smi" ] && [ -x "$smi" ] || continue
    gpus="$(timeout 20 "$smi" --showuse --showmemuse --showtemp --showpower 2>/dev/null | grep -v '^=*$' | grep -iE 'GPU\[|use|temp|power|vram' | head -40)"
    [ -n "$gpus" ] && break
  done
  if [ -z "$gpus" ]; then
    for d in /sys/class/drm/card*/device; do
      [ -r "$d/gpu_busy_percent" ] || continue
      hw="$(ls -d "$d"/hwmon/hwmon* 2>/dev/null | head -1)"
      busy="$(cat "$d/gpu_busy_percent" 2>/dev/null)"
      used="$(cat "$d/mem_info_vram_used" 2>/dev/null || echo 0)"; total="$(cat "$d/mem_info_vram_total" 2>/dev/null || echo 0)"
      temp="$(cat "$hw/temp1_input" 2>/dev/null || echo 0)"
      power="$(cat "$hw/power1_average" 2>/dev/null || cat "$hw/power1_input" 2>/dev/null || echo 0)"
      gpus="$gpus$(basename "$(dirname "$d")"): Last ${busy} %, VRAM $((used / 1048576)) / $((total / 1048576)) MiB, $((temp / 1000)) °C, $((power / 1000000)) W (sysfs)"$'\n'
    done
  fi
  printf '%s' "$gpus"
  echo
  if [ -s "$out/netz-pruefung.log" ]; then
    echo "== Netz-Prüfungen (zuletzt; das neueste bestandene Netz: Zweig netz/<Aufgabe>-<Servo>-bestanden)"
    tail -n 12 "$out/netz-pruefung.log" 2>/dev/null
    echo
  fi
  echo "== Updater (zuletzt)"
  tail -n 15 "$out/update.log" 2>/dev/null
  echo
  log="$(ls -t "$jobs_dir"/*/training.log 2>/dev/null | head -1)"
  if [ -n "$log" ]; then
    echo "== Training: $(basename "$(dirname "$log")"), begonnen $(stat -c %w "$log" 2>/dev/null)"
    head -c 4000 "$log" | tr -d '\000' | tr '\r' '\n' | grep -a -m 4 -v '^it ' || true
    tr -d '\000' < "$log" | tr '\r' '\n' | grep -a '^it ' | sed -n '1p'
    echo "..."
    tr -d '\000' < "$log" | tr '\r' '\n' | grep -a -v '^$' | tail -n 40
  fi
} > "$report" 2>/dev/null
# A commit on mag/bericht after the last (no force: the branch only grows), made without touching the
# checkout's files or index.
cd "$here" || exit 0
git fetch --quiet origin "+refs/heads/$branch:refs/remotes/origin/$branch" 2>/dev/null || true
parent="$(git rev-parse --verify --quiet "refs/remotes/origin/$branch" 2>/dev/null || true)"
blob="$(git hash-object -w "$report")" || exit 0
tree="$(printf '100644 blob %s\tbericht.txt\n' "$blob" | git mktree)" || exit 0
export GIT_AUTHOR_NAME="mag" GIT_AUTHOR_EMAIL="mag@kernengine.de" GIT_COMMITTER_NAME="mag" GIT_COMMITTER_EMAIL="mag@kernengine.de"
commit="$(git commit-tree "$tree" ${parent:+-p "$parent"} -m "mag: Bericht $(date -u '+%Y-%m-%d %H:%M UTC')")" || exit 0
if timeout 60 git push --quiet origin "$commit:refs/heads/$branch" 2>"$report.index"; then
  echo "$now" > "$stamp"
else
  echo "Kern Lehrer on mag: the report could not be sent to $branch: $(head -c 300 "$report.index")" >&2
  echo "$now" > "$stamp"   # (tried: again in ten minutes, not every five)
fi
exit 0
