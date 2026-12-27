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
# Every KERN_NETZ_EVERY (500) rounds the training's newest network goes to a branch of its own,
# netz/<task>-<run>-<round>, the run's first 8 characters (one file n.onnx, as the Pollen-Referenz
# workflow reads it; an earlier run's round of the same number stays its own): it can be checked
# from anywhere too - in Kern and against Pollen's simulator.
# A walking network (velocity) is checked before it goes out, on the robot it is trained for
# (kern_lehrer --eval: stand, forward, turn, 20 s each on the clean robot, then 32 episodes as
# training varies it): what the check says is the branch's second file, pruefung.txt, its verdict a
# line in build-hip/netz-pruefung.log (the report shows the last of them), and a network that
# passes is also the branch netz/<task>-<servo>-bestanden - the newest network to put on the duck,
# long before the training's last round (docs/lehrer-mag.md, "Netz-Prüfung").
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

# ---- the network, every KERN_NETZ_EVERY rounds (its own stamp: the report's ten minutes do not hold it)
send_network() {
  local every_rounds="${KERN_NETZ_EVERY:-500}" stamp_file="$out/.netz" info job round kind servo mass passes not_before toes head label tmp dir verdict ckpt
  current() {
    ask /v1/current | python3 -c '
import json, re, sys
try:
    j = json.load(sys.stdin)
except Exception:
    sys.exit(0)
job, it, kind = j.get("id") or "", int(j.get("networkIteration") or 0), j.get("taskKind") or ""
config = j.get("config") or {}
servo, mass, passes = config.get("servo") or "xl330", config.get("robotMass") or 0, config.get("endAfterPasses") or 0
not_before, toes = config.get("endNotBefore") or 0, config.get("robotToes") or 0
head = config.get("robotHead") or 0
if re.fullmatch(r"[0-9a-f-]{36}", job) and re.fullmatch(r"[a-z_]{1,40}", kind) and it > 0 and re.fullmatch(r"[a-z0-9-]{1,32}", servo) and isinstance(mass, (int, float)) and isinstance(toes, (int, float)) and isinstance(head, (int, float)) and type(passes) is int and type(not_before) is int:
    print(job, it, kind, servo, mass, passes, not_before, toes, head)' 2>/dev/null
  }
  info="$(current)"
  [ -n "$info" ] || return 0
  read -r job round kind servo mass passes not_before toes head <<< "$info"
  label="$job $((round / every_rounds))"
  [ "$(cat "$stamp_file" 2>/dev/null)" != "$label" ] || return 0
  [ -r "$jobs_dir/$job/network.onnx" ] || return 0
  tmp="$(mktemp)"
  cp "$jobs_dir/$job/network.onnx" "$tmp" 2>/dev/null || { rm -f "$tmp"; return 0; }
  # The learner as it stood with this network (the trainer saves both each time; on the disk, it is
  # large): kept if the network passes - what a later training can go on from, chosen by the check.
  ckpt="$out/.netz-learner.ckpt"
  cp "$jobs_dir/$job/learner.ckpt" "$ckpt" 2>/dev/null || rm -f "$ckpt"
  # (saved anew while it was copied: the round it names is no longer this one - next time)
  [ "$(current)" = "$info" ] || { rm -f "$tmp" "$ckpt"; return 0; }
  dir="$(mktemp -d)"
  mv "$tmp" "$dir/n.onnx"
  (
    cd "$here" || exit 0
    branch="netz/$kind-${job:0:8}-$round"   # (the run in the name: another run's round of the same number is another network)
    if git ls-remote --exit-code origin "refs/heads/$branch" >/dev/null 2>&1; then exit 0; fi
    # The check (a walking network; some minutes on one core, at the lowest priority). Whatever
    # becomes of it, the network goes out.
    verdict=""
    pruefer="${KERN_NETZ_PRUEFER:-$out/kern_lehrer}"
    if { [ "$kind" = velocity ] || [ "$kind" = standup ] || [ "$kind" = velstand ]; } && [ "${KERN_NETZ_PRUEFEN:-1}" = 1 ] && [ -x "$pruefer" ]; then
      # (one's own servo is its profile file of the checkout, kern/servos/<name>.json)
      profile="$servo"
      if [ -f "$here/kern/servos/$servo.json" ]; then profile="$here/kern/servos/$servo.json"; fi
      args=(--eval n.onnx --task "$kind" --profil "$profile")
      if [ "$mass" != 0 ]; then args+=(--masse "$mass"); fi
      if [ "${toes:-0}" != 0 ]; then args+=(--zehen "$toes"); fi
      if [ "${head:-0}" != 0 ]; then args+=(--kopf "$head"); fi
      {
        echo "Netz $kind, Runde $round (Lauf $job), geprüft auf mag $(date -u '+%Y-%m-%d %H:%M UTC')"
        echo "Trainer $(cat "$out/BUILD" 2>/dev/null): kern_lehrer ${args[*]}"
        echo
        (cd "$dir" && timeout "${KERN_NETZ_PRUEFEN_SECONDS:-2400}" nice -n 19 "$pruefer" "${args[@]}" 2>&1) || echo "(the check did not end: $?)"
      } > "$dir/pruefung.txt" 2>/dev/null
      verdict="$(grep -a -m 1 '^verdict: ' "$dir/pruefung.txt" 2>/dev/null || true)"
      printf '%s %s %s\n' "$(date -u '+%Y-%m-%d %H:%M')" "$branch" "${verdict:-verdict: none (the check did not end)}" >> "$out/netz-pruefung.log" 2>/dev/null || true
    fi
    blob="$(git hash-object -w "$dir/n.onnx")" || exit 0
    files="$(printf '100644 blob %s\tn.onnx\n' "$blob")"
    if [ -s "$dir/pruefung.txt" ] && check="$(git hash-object -w "$dir/pruefung.txt")"; then
      files="$(printf '%s\n100644 blob %s\tpruefung.txt\n' "$files" "$check")"
    fi
    tree="$(printf '%s\n' "$files" | git mktree)" || exit 0
    export GIT_AUTHOR_NAME="mag" GIT_AUTHOR_EMAIL="mag@kernengine.de" GIT_COMMITTER_NAME="mag" GIT_COMMITTER_EMAIL="mag@kernengine.de"
    commit="$(git commit-tree "$tree" -m "Netz $kind, Runde $round (Lauf $job)${verdict:+: $verdict}")" || exit 0
    timeout 120 git push --quiet origin "$commit:refs/heads/$branch" 2>/dev/null ||
      { echo "Kern Lehrer on mag: the network of round $round could not be sent to $branch" >&2; exit 0; }
    # A network that passes: the newest of them under one name (moved along, the only forced push here) -
    # and here on mag with the learner of its round, build-hip/bestanden/<task>-<servo>/ (n.onnx,
    # learner.ckpt, stand.txt: the run, the round, the verdict).
    # Of a run that ends by its checks, only a network of a check that counts ("endNotBefore") is that:
    # an earlier one - round 25 of a run begun as another network - does not take the place of the
    # network an ended run left there.
    counts=1
    if [ "$passes" -gt 0 ] && [ "$round" -lt "$not_before" ]; then counts=0; fi
    case "$counts $verdict" in "1 verdict: PASS"*)
      timeout 120 git push --quiet --force origin "$commit:refs/heads/netz/$kind-$servo-bestanden" 2>/dev/null ||
        echo "Kern Lehrer on mag: the passed network of round $round could not be sent to netz/$kind-$servo-bestanden" >&2
      if [ -s "$ckpt" ]; then
        kept="$out/bestanden/$kind-$servo"
        mkdir -p "$kept" 2>/dev/null &&
          cp "$dir/n.onnx" "$kept/n.onnx.new" && mv "$ckpt" "$kept/learner.ckpt.new" &&
          printf '%s %s %s\n' "$job" "$round" "$verdict" > "$kept/stand.txt.new" &&
          mv "$kept/n.onnx.new" "$kept/n.onnx" && mv "$kept/learner.ckpt.new" "$kept/learner.ckpt" && mv "$kept/stand.txt.new" "$kept/stand.txt" ||
          echo "Kern Lehrer on mag: the passed network of round $round could not be kept with its learner in $kept" >&2
        # A stand-up network is velstand's stand teacher only if it gets up as velstand shows it the duck
        # (kern_lehrer --als-lehrer: past 75 degrees without its joints; docs/lehrer.md section 12) - the
        # verdict beside it, als-lehrer.txt, for lehrer_remote.py's teachers().
        if [ "$kind" = standup ] && [ -x "$pruefer" ]; then
          rm -f "$kept/als-lehrer.txt"
          (cd "$dir" && timeout "${KERN_NETZ_PRUEFEN_SECONDS:-2400}" nice -n 19 "$pruefer" --eval n.onnx --task velstand --als-lehrer "${args[@]:4}" 2>&1) > "$dir/als-lehrer.txt" || true
          teacher="$(grep -a -m 1 '^verdict: ' "$dir/als-lehrer.txt" 2>/dev/null || true)"
          # (not a line " verdict: ": endAfterPasses counts those)
          printf '%s %s as velstand'"'"'s stand teacher: %s\n' "$(date -u '+%Y-%m-%d %H:%M')" "$branch" "${teacher:+${teacher#verdict: }}${teacher:-none (the check did not end)}" >> "$out/netz-pruefung.log" 2>/dev/null || true
          { printf '%s %s ' "$job" "$round"; echo "${teacher:-verdict: none}"; } > "$kept/als-lehrer.txt.new" && mv "$kept/als-lehrer.txt.new" "$kept/als-lehrer.txt"
        fi
      fi;;
    esac
    # A stage that ends by its checks ("endAfterPasses": N in the standing order): when the last N
    # networks of this run all passed, the training is asked to end - saved, as a person would end
    # it -, and the next stage begins. Its rounds ("iterations") stay the most it may take. With
    # "endNotBefore": R only the checks from round R on count (the recipe's curricula are through then).
    if [ "$passes" -gt 0 ] && [ -n "$verdict" ]; then
      last="$(grep -a -F " netz/$kind-${job:0:8}-" "$out/netz-pruefung.log" 2>/dev/null | grep -a ' verdict: ' |
        awk -v from="$not_before" '{ n = split($3, part, "-"); if (part[n] + 0 >= from + 0) print }' | tail -n "$passes")"
      if [ "$(printf '%s\n' "$last" | grep -c ' verdict: PASS')" -ge "$passes" ]; then
        if curl -fsS --max-time 30 -X POST -H 'X-Kern-Lehrer: 1' -H 'Content-Type: application/json' --data '{}' "$service_url/v1/jobs/$job/stop" >/dev/null 2>&1; then
          echo "Kern Lehrer on mag: the last $passes networks of the run $job passed - its training is ended at round $round (endAfterPasses)"
          printf '%s %s ended: the last %s networks passed\n' "$(date -u '+%Y-%m-%d %H:%M')" "netz/$kind-${job:0:8}-$round" "$passes" >> "$out/netz-pruefung.log" 2>/dev/null || true
        else
          echo "Kern Lehrer on mag: the run $job could not be asked to end after $passes passed networks" >&2
        fi
      fi
    fi
  )
  rm -rf "$dir"
  rm -f "$ckpt"
  echo "$label" > "$stamp_file"
}
send_network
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
