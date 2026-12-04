#!/usr/bin/env bash
# Bring the Lehrer's service on mag to the Studio's build (docs/lehrer-mag.md). Run it on mag, in the
# service's own checkout:
#   /opt/kern-lehrer/kern/tools/mag-lehrer-update.sh            the build that is live on kernengine.de
#   /opt/kern-lehrer/kern/tools/mag-lehrer-update.sh <commit>   that commit (a branch's head, say)
# The Studio and the service only talk to each other when they are the same build: after every release
# of the Studio this is the one step mag needs. It fetches, checks the commit out, builds kern_lehrer
# (HIP), writes the build's id for the service and restarts it. A job that is running is asked to
# stop and save first (the service does that on its stop); nothing else on mag is touched.
set -euo pipefail
here="$(cd "$(dirname "$0")/../.." && pwd)"
cd "$here"
sha="${1:-}"
if [ -z "$sha" ]; then
  sha="$(curl -fsS https://kernengine.de/editor/build.json | python3 -c 'import json,sys; print(json.load(sys.stdin)["sha"])')"
fi
git fetch --quiet origin
git checkout --quiet --detach "$sha"
sha="$(git rev-parse HEAD)"
# ROCm's compiler: HIPCC if set, else the one the last build here used (build-hip/.hipcc), else the one
# on PATH, else the newest /opt/rocm*/bin/hipcc. A login shell on mag does not have ROCm on its PATH:
# name the compiler once (HIPCC=/path/to/hipcc), and every later run finds it by itself.
remember="$here/build-hip/.hipcc"
hipcc="${HIPCC:-}"
if [ -z "$hipcc" ] && [ -f "$remember" ]; then hipcc="$(cat "$remember")"; fi
if [ -z "$hipcc" ]; then hipcc="$(command -v hipcc || true)"; fi
if [ -z "$hipcc" ]; then hipcc="$({ ls -d /opt/rocm*/bin/hipcc 2>/dev/null || true; } | sort -V | tail -1)"; fi
if [ -z "$hipcc" ] || ! command -v "$hipcc" >/dev/null; then
  echo "Kern Lehrer on mag: no hipcc found (HIPCC, $remember, PATH, /opt/rocm*/bin). Run again with HIPCC=/path/to/hipcc" >&2; exit 2
fi
# A ROCm unpacked somewhere of its own (on mag: under the home directory) is found by its tools only
# when they are told where it is; a ROCm of the system needs none of this.
rocm="$(cd "$(dirname "$hipcc")/.." && pwd)"
if ls "$rocm"/lib/libamdhip64.so* >/dev/null 2>&1; then
  export ROCM_PATH="${ROCM_PATH:-$rocm}" HIP_PATH="${HIP_PATH:-$rocm}"
  export PATH="$rocm/bin:$PATH" LD_LIBRARY_PATH="$rocm/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
fi
echo "Kern Lehrer on mag: building $sha with $hipcc"
HIPCC="$hipcc" KERN_LEHRER_HIP="${KERN_LEHRER_HIP:-1}" KERN_HIP_ARCH="${KERN_HIP_ARCH:-gfx906}" kern/tools/lehrer.sh "$here/build-hip"
printf '%s\n' "$hipcc" > "$remember"
echo "Kern Lehrer on mag: installing the service's files and restarting it (sudo)"
sudo install -o root -g root -m 755 kern/tools/mag-exclusive.py /usr/local/lib/kern-lehrer/mag-exclusive.py
sudo install -o root -g root -m 644 kern/tools/mag-lehrer.service /etc/systemd/system/mag-lehrer.service
sudo sed -i '/^KERN_LEHRER_BUILD=/d' /etc/kern-lehrer.env
printf 'KERN_LEHRER_BUILD=%s\n' "$sha" | sudo tee -a /etc/kern-lehrer.env >/dev/null
sudo systemctl daemon-reload
sudo systemctl restart mag-lehrer.service
# Running means: the service itself answers with this build (it listens on this machine).
sleep 1
info="$(curl -fsS --retry 10 --retry-connrefused --retry-delay 1 -H 'X-Kern-Lehrer: 1' http://127.0.0.1:8799/v1/info || true)"
running="$(printf '%s' "$info" | python3 -c 'import json,sys; print(json.load(sys.stdin)["build"])' 2>/dev/null || true)"
if [ "$running" = "$sha" ]; then
  echo "Kern Lehrer on mag: running build $sha"
else
  echo "Kern Lehrer on mag: the service does not answer with build $sha (journalctl -u mag-lehrer.service)" >&2; exit 1
fi
