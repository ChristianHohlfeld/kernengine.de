# Firmware der IMU-Platine (imu_to_dxl)

Die kleine Platine am Rumpf der Micro Duck: STM32G031F8 und LSM6DSV16X (SFLP-Quaternion, Gyro), am
Servo-Bus mit Feetech-Protokoll, ID 200, 1 Mbit/s, der 15-Byte-Block ab Register 56. Kern liest ihn wie
Pollens Laufzeit (`kern/robot`, `ImuDecoder`) und stellt die Platine im Sync-Read an den Platz, an dem sie
antwortet: diese Firmware hinter die Servos. Es gibt Platinen mit anderer Firmware am selben Bus – die FT6-Platine
(meldet Firmware 6.0, Modell 0.242) antwortet nur als erste ID –; welchen Platz die Platine einer Ente hat, findet
Kern am Bus selbst (`find_imu_place`, `kern/docs/roboter.md`).

| | |
|---|---|
| Herkunft | fanhao375/microduck-replica `hardware/imu_to_dxl/firmware` (Version 0.2.0), Commit 6b28fcd, MIT (`LICENSE`) |
| Treiber | CMSIS 6.2.0 (Apache-2.0, dazu dessen GCC-Header `cmsis_gcc.h`, `m-profile/cmsis_gcc_m.h`), ST cmsis-device-g0 f576c24 (Apache-2.0), ST lsm6dsv16x-pid 2808e5c (BSD-3-Clause) – `DEPENDENCIES.md` |
| Unverändert | `Core/`, `Drivers/`, `Tests/` wie im Original |
| Kerns Teil | `gcc/` (Vektortabelle aus STs Startup, Speicheraufteilung wie die Scatter-Datei), `build.sh` (GCC statt Keil), `host/` |

```
kern/firmware/imu_board/build.sh            # arm-none-eabi-gcc: imu_to_dxl.elf / .hex / .bin
kern/firmware/imu_board/host/run.sh         # ohne Hardware: die Tests der Firmware und die Firmware an Kerns Bus
```

`host/kern_bus_test.cpp` setzt das echte `protocol.c` und `control_table.c` der Firmware auf einen Bus mit
Kerns 15 HD-1910 (VirtualBus): Kerns `Bus` findet die Platine (Modell 0x4D44, Firmware 0.2), Kerns `Robot`
liest 500 Takte lang Servos und Platine in einem Sync-Read – die Platine hört die Antworten der Servos mit
und antwortet an ihrer Stelle, jedes Mal (0 verworfen, 0 Prüfsummenfehler).

Flashen über SWD (ST-Link oder J-Link), z. B. mit OpenOCD:

```
openocd -f interface/stlink.cfg -f target/stm32g0x.cfg -c "program imu_to_dxl.hex verify reset exit"
```

Die CI baut die Firmware und veröffentlicht sie als `https://kernengine.de/robot/imu_to_dxl.hex`.
Laut Original ist 0.2.0 am echten Bus noch nicht lange gelaufen; die Replik nennt eine Version 1.0.0, die
mit echten Servos zusammen gemessen wurde – beide liefern denselben Block (`README.original.md`).
