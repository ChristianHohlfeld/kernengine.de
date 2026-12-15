#!/usr/bin/env bash
# The built duck's weight, weighed, into the standing order (docs/eigene-ente.md, "Wiegen"): one
# command, from a checkout of the repository with `gh` logged in.
#   kern/tools/ente-gewicht.sh 812            the weight in grams (with the battery), or in kg (0.812)
#   kern/tools/ente-gewicht.sh 812 --nur-datei    only writes kern/tools/mag-auftrag.json (commit it yourself)
#   kern/tools/ente-gewicht.sh 812 --nicht-mergen opens the pull request and leaves the merge to you
#   kern/tools/ente-gewicht.sh 820 --berechnet    (with or without one of the two above) the weight is
#                                                 reckoned from the parts, not weighed: the note says so
# It writes "robotMass" (kg) into kern/tools/mag-auftrag.json and a sentence into the order's note,
# commits that on a branch gewicht/<grams>g, opens a pull request, waits for its checks (about 50
# minutes) and merges it when they are green. mag then takes the release by itself and trains for
# this weight - going on from the training it has, not from nothing (docs/lehrer-mag.md, "Weiter
# statt von null").
set -euo pipefail
cd "$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
file=kern/tools/mag-auftrag.json
weight="${1:-}"
mode="" reckoned=0
for arg in "${@:2}"; do
  case "$arg" in
    --berechnet) reckoned=1;;
    --nur-datei|--nicht-mergen) if [ -n "$mode" ]; then weight=""; fi; mode="$arg";;
    *) weight="";;
  esac
done
# Grams or kilograms: a Micro Duck weighs 0.3 to 2 kg (the trainer's own limits, kern_lehrer --masse).
kg="$(python3 - "$weight" <<'PY' 2>/dev/null || true
import sys
text = sys.argv[1].strip().lower().replace(",", ".")
for unit in ("kg", "g"):
    if text.endswith(unit):
        text = text[: -len(unit)].strip()
        break
value = float(text)
if value >= 300:      # grams
    value /= 1000
if 0.3 <= value <= 2:
    print(f"{value:.3f}".rstrip("0").rstrip("."))
PY
)"
if [ -z "$kg" ]; then
  echo "usage: kern/tools/ente-gewicht.sh <weight> [--nur-datei | --nicht-mergen]" >&2
  echo "  the built duck with its battery, in grams (812) or kilograms (0.812): 300 g to 2 kg" >&2
  exit 2
fi
grams="$(python3 -c 'import sys; print(round(float(sys.argv[1]) * 1000))' "$kg")"
if [ "$mode" != --nur-datei ]; then
  command -v gh >/dev/null || { echo "ente-gewicht.sh: gh (GitHub's CLI) is needed, or --nur-datei" >&2; exit 2; }
  [ -z "$(git status --porcelain --untracked-files=no)" ] || { echo "ente-gewicht.sh: the checkout has changes of its own; commit or stash them first (or --nur-datei)" >&2; exit 2; }
  git fetch --quiet origin main
  git checkout --quiet -B "gewicht/${grams}g" origin/main
fi
python3 - "$file" "$kg" "$grams" "$reckoned" <<'PY'
import json, re, sys, datetime
path, kg, grams = sys.argv[1], sys.argv[2], sys.argv[3]
text = open(path, encoding="utf-8").read()
order = json.loads(text)
if order.get("servo") is None:
    sys.exit("ente-gewicht.sh: the standing order names no servo; the weight belongs to the HD-1910 duck's order")
today = datetime.date.today()
sentence = f" Gewogen {today.day}.{today.month}.{today.year}: die gebaute Ente wiegt {grams} g (robotMass {kg}); das Training geht damit weiter, vom Stand des Laufs davor."
if sys.argv[4] == "1":
    sentence = f" Berechnet {today.day}.{today.month}.{today.year}, nicht gewogen: die gebaute Ente wiegt nach ihren Teilen {grams} g (robotMass {kg}; docs/kalibrierung.md, Das Gewicht); das Training geht damit weiter, vom Stand des Laufs davor. Die Waage ersetzt die Zahl."
# The file as it is written, line for line: "robotMass" after "servo", the sentence at the note's end.
if '"robotMass"' in text:
    text, n = re.subn(r'("robotMass"\s*:\s*)[0-9.eE+-]+', lambda m: m.group(1) + kg, text, count=1)
else:
    text, n = re.subn(r'(\n(\s*)"servo"\s*:\s*"[^"]*",)', lambda m: m.group(1) + "\n" + m.group(2) + '"robotMass": ' + kg + ",", text, count=1)
if n != 1:
    sys.exit("ente-gewicht.sh: cannot place \"robotMass\" in " + path)
if "note" in order:
    text, n = re.subn(r'("note"\s*:\s*"(?:[^"\\]|\\.)*)(")', lambda m: m.group(1) + sentence.replace('"', '\\"') + m.group(2), text, count=1)
    if n != 1:
        sys.exit("ente-gewicht.sh: cannot extend the note in " + path)
after = json.loads(text)
if after.get("robotMass") != float(kg) or {k: v for k, v in after.items() if k not in ("robotMass", "note")} != {k: v for k, v in order.items() if k not in ("robotMass", "note")}:
    sys.exit("ente-gewicht.sh: the order would not be what it was plus the weight; nothing written")
open(path, "w", encoding="utf-8").write(text)
PY
echo "$file: \"robotMass\": $kg ($grams g)"
if [ "$mode" = --nur-datei ]; then exit 0; fi
if git diff --quiet -- "$file"; then echo "the standing order has this weight already; nothing to do"; exit 0; fi
git add "$file"
what="wiegt"; how="mit Akku gewogen"
if [ "$reckoned" = 1 ]; then what="wiegt nach ihren Teilen"; how="aus ihren Teilen berechnet, nicht gewogen"; fi
git commit --quiet -m "Dauerauftrag: die gebaute Ente $what $grams g"
git push --quiet --force -u origin "gewicht/${grams}g"
url="$(gh pr create --title "Dauerauftrag: die gebaute Ente $what $grams g" --body "Die gebaute Ente, $how: **$grams g** (\`\"robotMass\": $kg\` in \`kern/tools/mag-auftrag.json\`, eingetragen mit \`kern/tools/ente-gewicht.sh\`). mag holt das Release nach dem Merge von selbst und trainiert für dieses Gewicht weiter, vom Stand des laufenden Trainings (docs/lehrer-mag.md, „Weiter statt von null“).")"
echo "$url"
if [ "$mode" = --nicht-mergen ]; then echo "merge it when its checks are green: gh pr merge --merge $url"; exit 0; fi
echo "waiting for the checks (about 50 minutes; Ctrl-C leaves the pull request open - merge it later: gh pr merge --merge $url)"
sleep 30   # (the checks appear a little after the pull request)
if gh pr checks "$url" --watch --interval 60 >/dev/null; then
  gh pr merge --merge "$url"
  echo "merged. mag takes the release within some minutes of its publication (about an hour from now) and trains on for $grams g."
else
  echo "ente-gewicht.sh: a check failed; the pull request stays open: $url" >&2
  exit 1
fi
