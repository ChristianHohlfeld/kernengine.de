#!/usr/bin/env bash
# Puts kern_robotd on the duck's Radxa (docs/roboter.md "Auf der Ente"), as root:
#
#   curl -fsSL https://kernengine.de/robot/install.sh | sudo bash
#   sudo kern/tools/install_robotd.sh [--port /dev/ttyUSB0] [--replace] [--build] [--tailscale | --lan]
#
# What it does, and nothing else:
#   1. the daemon: the CI's arm64 build from https://kernengine.de/robot/kern_robotd-arm64, or (--build, or
#      no download) built here from a checkout of the repository (g++, libssl-dev)
#   2. the robot's policy set (Pollen's microduck-policies and Kern's networks) and Kern Studio for offline use,
#      from https://kernengine.de/editor/
#   3. /etc/kern-robot.conf (the servo bus, the ports) - kept when it is there
#   4. how the duck is reached (kern-duck access): by the devices of your tailnet when Tailscale runs on the board
#      (--tailscale: installs it and logs the board in; --lan: leaves it out), and in its own network with its key
#   5. the service kern-robotd (systemd), enabled and started - the duck's one daemon, it starts with the board
# At its end it prints the link to open on a phone or a computer. `sudo kern-duck` prints it again.
# With --replace it stops and disables the replica's own services that hold the servo bus (robotd, studio).
# The calibration file /etc/robot/feetech-ft5/hd1910-calibration.toml is read, never overwritten here.
set -euo pipefail
site="${KERN_SITE:-https://kernengine.de}"
port="" replace=0 build=0 access=""
while [ $# -gt 0 ]; do
  case "$1" in
    --port) port="$2"; shift 2 ;;
    --replace) replace=1; shift ;;
    --build) build=1; shift ;;
    --tailscale | --lan) access="$1"; shift ;;
    *) echo "usage: install_robotd.sh [--port /dev/ttyUSB0] [--replace] [--build] [--tailscale | --lan]" >&2; exit 2 ;;
  esac
done
[ "$(id -u)" = 0 ] || { echo "install_robotd.sh: run it as root (sudo)" >&2; exit 1; }
here="$(cd "$(dirname "${BASH_SOURCE[0]:-$0}")" 2>/dev/null && pwd || true)"
mkdir -p /opt/kern-robot/bin /opt/kern-robot/policies /opt/kern-robot/web/editor/microduck /opt/kern-robot/web/editor/policies /var/lib/kern-robot

# 1. the daemon
got=0
if [ "$build" = 0 ] && [ "$(uname -m)" = aarch64 ]; then
  if curl -fsSL --retry 3 -o /opt/kern-robot/bin/kern_robotd.new "$site/robot/kern_robotd-arm64"; then
    chmod +x /opt/kern-robot/bin/kern_robotd.new && mv /opt/kern-robot/bin/kern_robotd.new /opt/kern-robot/bin/kern_robotd && got=1
  fi
fi
if [ "$got" = 0 ]; then
  if [ -z "$here" ] || [ ! -f "$here/build_robotd.sh" ]; then
    command -v git >/dev/null || apt-get install -y git
    rm -rf /opt/kern-robot/src && git clone --depth 1 https://github.com/ChristianHohlfeld/kernengine.de /opt/kern-robot/src
    here=/opt/kern-robot/src/kern/tools
  fi
  dpkg -s g++ libssl-dev >/dev/null 2>&1 || { apt-get update && apt-get install -y g++ libssl-dev; }
  "$here/build_robotd.sh" /opt/kern-robot/build/kern_robotd
  install -m 755 /opt/kern-robot/build/kern_robotd /opt/kern-robot/bin/kern_robotd
fi
dpkg -s libssl3 >/dev/null 2>&1 || dpkg -s libssl3t64 >/dev/null 2>&1 || { apt-get update && apt-get install -y libssl3 || apt-get install -y libssl3t64; }

# what the system pages use: speaker and microphone (ALSA), speech, the camera's still, Wi-Fi, downloads
missing=""
for pkg in alsa-utils espeak-ng ffmpeg curl network-manager; do dpkg -s "$pkg" >/dev/null 2>&1 || missing="$missing $pkg"; done
if [ -n "$missing" ]; then apt-get update -q && apt-get install -y -q $missing || echo "could not install:$missing (the pages that need them say so)"; fi

# 2. Kern Studio and the policy set (the duck serves its Studio itself: no internet needed in the field).
# The Studio on the duck is the published one, whole: robot/studio.txt names every file it consists of (editor/:
# the page, the Micro Duck's networks, the Lehrer's module, the example project; generated/: the classes of the built-in
# levels' Blueprints and the compiler of a changed one - with them Play starts on the duck's page as on kernengine.de)
# with its SHA-256. Every file is checked against its sum; one that is there with its sum is not fetched again.
# build.json, which says what build the files are, comes last: it is true once the others are there.
web=/opt/kern-robot/web
studio_list="$(curl -fsSL --retry 3 "$site/robot/studio.txt" 2>/dev/null || true)"
studio_missing=""
sum_of() { sha256sum "$1" 2>/dev/null | cut -d' ' -f1; }
if [ -n "$studio_list" ]; then
  echo "Kern Studio for the duck ($(printf '%s\n' "$studio_list" | grep -c .) files; only new and changed ones are fetched):"
  while read -r sum file; do
    [ -n "$file" ] || continue
    case "$file" in *..*) continue ;; editor/*|generated/*) ;; *) continue ;; esac
    [ "$(sum_of "$web/$file")" = "$sum" ] && continue
    mkdir -p "$(dirname "$web/$file")"
    echo "  $file"
    if curl -fsSL --retry 3 -o "$web/$file.new" "$site/$file" 2>/dev/null && [ "$(sum_of "$web/$file.new")" = "$sum" ]; then
      mv "$web/$file.new" "$web/$file"
    else
      rm -f "$web/$file.new"; studio_missing="$studio_missing $file"
    fi
  done <<EOF
$(printf '%s\n' "$studio_list" | grep -v ' editor/build\.json$')
$(printf '%s\n' "$studio_list" | grep ' editor/build\.json$')
EOF
else
  studio_missing=" robot/studio.txt"
fi
# Pollen's set lies in the Studio's folder; the daemon's folder gets all of it but
# alpha_walking.onnx. This duck's walking network is the one kern_robotd carries (trained for its
# HD-1910 servos) or one Kern's Lehrer trained that was put there - an update does not take that away,
# and Pollen's (for XL330 servos) is never the duck's: one left there by an earlier install goes.
studio=$web/editor/microduck
if [ -n "$here" ] && [ -d "$here/../third_party/microduck" ]; then cp "$here"/../third_party/microduck/*.onnx "$studio/" 2>/dev/null || true; fi
for f in "$studio"/*.onnx; do
  [ -f "$f" ] || continue
  if [ "$(basename "$f")" != alpha_walking.onnx ]; then cp "$f" /opt/kern-robot/policies/ 2>/dev/null || true; fi
done
if cmp -s "$studio/alpha_walking.onnx" /opt/kern-robot/policies/alpha_walking.onnx 2>/dev/null; then rm -f /opt/kern-robot/policies/alpha_walking.onnx; fi

# 3. the settings
if [ ! -f /etc/kern-robot.conf ]; then
  if [ -z "$port" ]; then
    port="$(ls /dev/ttyUSB* /dev/ttyACM* 2>/dev/null | head -1 || true)"
    [ -n "$port" ] || port=/dev/ttyS3
  fi
  printf 'KERN_ROBOT_PORT=%s\nKERN_ROBOT_HTTP=8080\nKERN_ROBOT_HTTPS=8443\n' "$port" > /etc/kern-robot.conf
elif [ -n "$port" ]; then
  sed -i "s|^KERN_ROBOT_PORT=.*|KERN_ROBOT_PORT=$port|" /etc/kern-robot.conf
fi

# 4. the duck's one command, and how the duck is reached
if [ -n "$here" ] && [ -f "$here/kern-duck" ]; then install -m 755 "$here/kern-duck" /usr/local/bin/kern-duck
else curl -fsSL --retry 3 -o /usr/local/bin/kern-duck "$site/robot/kern-duck" && chmod 755 /usr/local/bin/kern-duck; fi
# (the settings only: the service starts below)
/usr/local/bin/kern-duck access-set $access

# 5. the service
if [ "$replace" = 1 ]; then
  for s in robotd studio robot-studio; do
    if systemctl list-unit-files "$s.service" >/dev/null 2>&1 && systemctl list-unit-files "$s.service" | grep -q "^$s.service"; then
      systemctl disable --now "$s.service" && echo "stopped and disabled $s.service (it held the servo bus)"
    fi
  done
fi
if [ -n "$here" ] && [ -f "$here/kern-robotd.service" ]; then cp "$here/kern-robotd.service" /etc/systemd/system/kern-robotd.service
else curl -fsSL --retry 3 -o /etc/systemd/system/kern-robotd.service "$site/robot/kern-robotd.service"; fi
# The service's command is the unit's above. A drop-in that sets another one was written for another daemon: with
# options this one does not have, the service ends before it starts and the duck is offline (seen on a duck whose
# daemon had been changed: "--single-rise", exit 2). Such a drop-in is set aside - not deleted - and said; drop-ins
# that set anything else stay.
dropins=/etc/systemd/system/kern-robotd.service.d
if [ -d "$dropins" ]; then
  for f in "$dropins"/*.conf; do
    [ -f "$f" ] || continue
    if grep -q '^[[:space:]]*ExecStart' "$f"; then
      mkdir -p /var/lib/kern-robot/set-aside
      to="/var/lib/kern-robot/set-aside/$(basename "$f").$(date +%Y%m%d-%H%M%S)"
      mv "$f" "$to" && echo "set aside $f: it replaced the service's command (kept as $to)"
    fi
  done
fi
systemctl daemon-reload
systemctl enable kern-robotd.service
# One daemon has the duck, and it is the service's. A kern_robotd started by hand - beside the service, or left
# from an earlier try - ends here; the service starts the one.
systemctl stop kern-robotd.service 2>/dev/null || true
for pid in $(pgrep -x kern_robotd 2>/dev/null || true); do
  echo "ending a kern_robotd started by hand (pid $pid): the service starts the duck's daemon"
  kill "$pid" 2>/dev/null || true
done
for _ in 1 2 3 4 5 6 7 8 9 10; do pgrep -x kern_robotd >/dev/null 2>&1 || break; sleep 0.5; done
for pid in $(pgrep -x kern_robotd 2>/dev/null || true); do kill -9 "$pid" 2>/dev/null || true; done
systemctl start kern-robotd.service || true   # (whether it runs is asked below, with its last words when it does not)
sleep 2
systemctl --no-pager --lines 5 status kern-robotd.service || true
if ! systemctl is-active --quiet kern-robotd.service; then
  echo
  echo "kern_robotd did NOT start. Its last words:" >&2
  journalctl -u kern-robotd.service --no-pager --lines 8 >&2 2>/dev/null || true
  echo "If another program has the servo bus (the replica's robotd or studio): run this installer with --replace." >&2
  exit 1
fi
if [ -n "$studio_missing" ]; then
  echo >&2
  echo "Not everything of Kern Studio reached the duck (missing or not as published):$studio_missing" >&2
  echo "The duck runs; its own Studio may lack these. Update again when the board is online (Roboter panel > Updates)." >&2
fi
echo
/usr/local/bin/kern-duck where
