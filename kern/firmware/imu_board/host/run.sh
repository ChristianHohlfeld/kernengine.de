#!/usr/bin/env bash
# The IMU board's firmware on the host (no hardware): its own tests (Tests/: control table, IMU driver,
# protocol - as the firmware's Tools/test.ps1 runs them, here with gcc) and the firmware's protocol on one bus
# with Kern's servos, mastered and read by Kern (host/kern_bus_test.cpp).
#   kern/firmware/imu_board/host/run.sh [out-dir]
set -euo pipefail
fw="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
kern="$(cd "$fw/../.." && pwd)"
out="${1:-$(mktemp -d)}"
mkdir -p "$out"
cc="${CC:-cc}" cxx="${CXX:-c++}"
"$cc" -std=c11 -Wall -Wextra -Werror -O0 -g -I "$fw/Core/Inc" "$fw/Tests/control_table_test.c" "$fw/Core/Src/control_table.c" -o "$out/control_table_test"
"$out/control_table_test"
"$cc" -std=c11 -D__weak= -I "$fw/Tests/imu_board" -I "$fw/Core/Inc" -I "$fw/Drivers/LSM6DSV16X" "$fw/Tests/imu_test.c" "$fw/Core/Src/imu.c" "$fw/Drivers/LSM6DSV16X/lsm6dsv16x_reg.c" -lm -o "$out/imu_test"
"$out/imu_test"
"$cc" -std=c11 -Wall -Wextra -Werror -O0 -g -I "$fw/Core/Inc" "$fw/Tests/protocol_test.c" "$fw/Core/Src/protocol.c" -o "$out/protocol_test"
"$out/protocol_test"
# the firmware's protocol and control table with Kern's bus, servos and robot
for c in protocol control_table; do "$cc" -std=c11 -O1 -I "$fw/Core/Inc" -c "$fw/Core/Src/$c.c" -o "$out/fw_$c.o"; done
"$cxx" -std=c++20 -O1 -fno-exceptions -fno-rtti -Wall -Wextra -Wno-unused-parameter -Werror -I "$kern/include" -I "$fw/Core/Inc" \
  "$fw/host/kern_bus_test.cpp" "$kern"/src/robot/*.cpp "$kern/src/core/json.cpp" "$kern/src/core/base.cpp" "$out/fw_protocol.o" "$out/fw_control_table.o" -lm -o "$out/kern_bus_test"
"$out/kern_bus_test"
