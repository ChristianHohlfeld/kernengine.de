#!/bin/sh
set -eu
d=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
cd "$d/../.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
g++ -std=c++20 -Iinclude -fno-exceptions -fno-rtti -Wall -Wextra -Wno-unused-parameter -Werror -fsyntax-only tools/kern_robotd.cpp
echo "PASS C++20 kern_robotd.cpp syntax"
g++ -std=c++20 -ffunction-sections -fdata-sections -Wl,--gc-sections -O1 -Iinclude -Itools "$d/test_virtual.cpp" src/robot/robot.cpp src/robot/feetech.cpp src/robot/imu.cpp src/robot/calibration.cpp -o "$tmp/t"
sed "s/20 21/20 20/" "$d/microduck.profile" >"$tmp/bad"
"$tmp/t" "$d/microduck.profile" "$tmp/bad" "$tmp"
