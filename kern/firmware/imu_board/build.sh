#!/usr/bin/env bash
# Builds the IMU board's firmware (STM32G031F8, LSM6DSV16X; Feetech ID 200, 1 Mbit/s, block at 56) with GCC:
# the sources of the Keil project (Core, Drivers: CMSIS 6.2.0 with its GCC headers, ST's G0 device files,
# ST's LSM6DSV16X driver), the vector table and memory layout of its startup and scatter file (gcc/).
#   kern/firmware/imu_board/build.sh [out-dir]       -> imu_to_dxl.elf / .hex / .bin
# Needs arm-none-eabi-gcc (apt: gcc-arm-none-eabi). Flashing: SWD (ST-Link / J-Link), e.g.
#   openocd -f interface/stlink.cfg -f target/stm32g0x.cfg -c "program imu_to_dxl.hex verify reset exit"
set -euo pipefail
fw="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
out="${1:-$fw/build}"
mkdir -p "$out"
cc="${ARM_CC:-arm-none-eabi-gcc}"
# Cortex-M0+, C11, size-optimised, the device and the 16 MHz crystal (DEPENDENCIES.md: the Keil build's defines)
flags=(-mcpu=cortex-m0plus -mthumb -std=c11 -Os -g -Wall -Wextra -ffunction-sections -fdata-sections
       -DSTM32G031xx -DHSE_VALUE=16000000
       -I"$fw/Core/Inc" -I"$fw/Drivers/CMSIS/Include" -I"$fw/Drivers/CMSIS/Device/ST/STM32G0xx/Include" -I"$fw/Drivers/LSM6DSV16X")
sources=("$fw"/Core/Src/*.c "$fw/Drivers/LSM6DSV16X/lsm6dsv16x_reg.c" "$fw/Drivers/CMSIS/Device/ST/STM32G0xx/Source/system_stm32g0xx.c" "$fw/gcc/startup_stm32g031_gcc.c")
"$cc" "${flags[@]}" "${sources[@]}" -T "$fw/gcc/stm32g031.ld" -Wl,--gc-sections -Wl,-Map,"$out/imu_to_dxl.map" --specs=nano.specs --specs=nosys.specs -o "$out/imu_to_dxl.elf"
arm-none-eabi-objcopy -O ihex "$out/imu_to_dxl.elf" "$out/imu_to_dxl.hex"
arm-none-eabi-objcopy -O binary "$out/imu_to_dxl.elf" "$out/imu_to_dxl.bin"
arm-none-eabi-size "$out/imu_to_dxl.elf"
