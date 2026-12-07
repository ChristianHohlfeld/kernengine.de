# Roboter: die echte Micro Duck in Kern

Die echte Ente (Feetech HD-1910-Servos und die IMU-Platine an einem Halbduplex-Bus, Radxa Zero 3W)
läuft ohne fremde Werkzeuge: kein FD-Programm, keine Studio-Python-App, kein robotd. Kern hat dafür
drei Teile:

| Teil | Wo | Was |
|---|---|---|
| Bus, Servos, IMU, Kalibrierdatei | `include/kern/robot/robot.h`, `src/robot/` | portables C++ (auch WebAssembly), ohne Threads und Dateien |
| Daemon auf der Ente | `tools/kern_robotd.cpp`, `tools/build_robotd.sh` | serielle Schnittstelle 1 Mbit/s, liefert Kern Studio aus, WebSocket `/robot/ws` |
| Oberfläche | `web/studio/robot.mjs` | Panel „Roboter“ in Kern Studio neben dem Lehrer |

## Deckungsgleich mit dem Original

Jeder Teil ist dem Original nachgebaut und wird gegen dessen aufgezeichnete Bytes geprüft
(`tests/robot_cases.h`, Vektoren `tests/robot_vectors.inc`, erzeugt von `tools/robot_vectors.py` aus
fanhao375/microduck-replica `software/studio`):

| Kern | Original | Test |
|---|---|---|
| `Bus` | `studio/bus/feetech.py` FeetechBus (Protokoll v1: PING, READ, WRITE, SYNC_READ, SYNC_WRITE, REBOOT 0x08, Kalibrieren 0x0B, ID ändern) | `robot_bus_is_byte_identical_to_the_replica`: 26 Operationen, jedes Byte auf der Leitung gleich |
| `VirtualBus`, `VirtualServo`, `VirtualImu` | `studio/bus/sim_bus.py` SimSerial (HD-1910 auf Protokollebene: Firmware 3.46, Phase 52, P32/D40 ab Werk, Offset, Herabhängen ohne Drehmoment) | dieselben Antworten in derselben Aufzeichnung |
| `ServoOps` | `studio/servo_ops.py` ServoOps (die Servo-Seite des Studios) | `robot_servo_page_is_byte_identical_to_the_studio`: Halten mit den Gains des Hauptprogramms, Ziele mit Rücklesen, Profil- und Streaming-Bewegung, offizielle Posen, Nullpunkt-Kalibrierung (0x0B, Rückfall Register 31, Ausgleich des Herabhängens), Rückgängig, Suche 0–253, Register-Dump, Register schreiben, Neustart, neue IDs – jedes Byte gleich |
| `parse_calibration`, `format_calibration` | `studio/commit.py` render_calibration, Datei `/etc/robot/feetech-ft5/hd1910-calibration.toml` | Studio-Datei gelesen und Zeichen für Zeichen wieder geschrieben; `raw = zero_raw + rad · direction · 4096/τ` wie `_raw_position` |
| `ImuDecoder` | Pollen `duck-control/src/imu.rs` SflpDecoder (Gyro 17,5 mdps/LSB, Quaternion als binary16, Montage-Quaternion, letzter guter Wert gehalten, Median aus drei) | Pollens Unit-Tests eins zu eins |
| `Robot::read/write/arm` | Laufzeit: ein Sync-Read `[200, 20..24, 30..34, 10..14]` ab 56 mit 15 Bytes, ein Sync-Write der Ziele, Gains als RAM-Block 48..51 | `robot_reads_and_drives_the_virtual_duck` |

Nicht übernommen (gehört nicht zum Bus): Logbuch-Texte des Studios (Kern meldet auf Englisch, die
Oberfläche übersetzt), das Verschieben gespeicherter Posen nach einer Kalibrierung (Kern speichert
Posen als Lehrer-Keyframes in Modell-Radiant, sie hängen nicht am Rohwert), die „Lebendigkeit“
(zufällige Kopfbewegungen).

## Auf der Ente

```
kern/tools/build_robotd.sh                      # auf der Radxa (oder CXX=aarch64-linux-gnu-g++)
build-robotd/kern_robotd --port /dev/ttyS3 --web <Kern-Web-Build> --http 8080
```

Dann im Browser (Handy im selben Netz): `http://<ente>:8080/studio/` → **Roboter**. Kern Studio
kommt dabei von der Ente selbst; die Seite und der WebSocket haben denselben Ursprung. Von
`https://kernengine.de` aus lässt der Browser keine Verbindung zu `ws://` im lokalen Netz zu – das
Panel sagt dann, welche Adresse zu öffnen ist.

Ohne Ente: `kern_robotd --virtual --web kern/web` – derselbe Daemon auf dem HD-1910-Simulator.

## Das Panel

- **Servos**: 15 Zeilen in Pollens Reihenfolge (Winkel in Modell-Grad, Rohwert, °C, V, mA), je Servo
  Halten/Loslassen und ±20 Schritte; *Alle halten* (Ziel erst auf die aktuelle Stellung, Gains des
  Hauptprogramms P5 D0 Limit 1000), *Alle loslassen* (sofort aus, gesperrt bis wieder gehalten wird),
  *Stopp*. Dazu die IMU (Schwerkraft, Gyro).
- **Neue Servos (IDs)**: Suche 0–253; ein neuer Servo (ab Werk ID 1) bekommt die ID seines Platzes
  (10–14 rechtes Bein, 20–24 linkes Bein, 30–34 Hals/Kopf/Schnabel). 200 ist die IMU-Platine und
  wird nie vergeben; eine belegte ID wird abgelehnt.
- **Posen**: die offiziellen Keyframes Null, Stehen, Sitzen, Falten (Falten mit 88° am Knie).
- **Nullpunkt-Kalibrierung**: ausgewählte Servos, Vorschau mit Abweichung in Grad (über 30° wird
  nachgefragt), Sicherung der alten Offsets, Rückgängig.
- **Lehrer**: *Puppe folgt der Ente* – die Puppe auf der Posier-Bühne nimmt die Stellung der echten
  Ente an (Studio-Befehl `trainerMirror`), mit *+ Keyframe* wird sie Teil der Bewegung. *Ente
  übernimmt die Pose der Puppe* – die 14 Gelenke der Puppe als Ziele (der Schnabel bleibt).
- **Laufen (Kern-Netz)**: siehe unten.
- **Kalibrierdatei**: lesen, prüfen (15 Gelenke in fester Reihenfolge, Richtung ±1, Rohwert 0–4095),
  speichern.

## Laufen

`kern_robotd` fährt die Ente selbst mit einem Netz (Standard `velstand.onnx`, `--policy`), in der
Schleife der Laufzeit: 50 Hz, je Takt ein Sync-Read (IMU + 15 Servos), Beobachtung wie im Training
(`docs/walker.md`: Gyro, Schwerkraft, Gelenke minus Default-Pose aus den Metadaten des Netzes,
Gelenkgeschwindigkeiten, letzte Aktion, Twist), Ziel = Default + 0,9 · Aktion, Tiefpass Kopf 0,5 /
Beine 0,7, begrenzt auf eine Umdrehung (robotd-params, safety.rs). Davor: Arm wie das Hauptprogramm
(Gains als RAM-Block, Rücklesen), eine Sekunde Aufrichten in die Default-Pose, Start erst mit
bereiter IMU (25 Quaternionen). Laufen ist nur erlaubt, wenn die Kalibrierdatei
`motion_enabled = true` und `imu_mount_verified = true` sagt – dieselbe Sperre wie bei der
Laufzeit der Replik. Kippt der Rumpf über 26° (Schwerkraft z > −0,90, drei Takte), lässt sie los.

Noch nicht übernommen aus robotd: der Pick-up-Detektor (Pause beim Hochheben), das kontrollierte
Fallen mit weichem Gain und das Aufstehen danach, die übrigen Netze (Sitzen, Aufheben). In der
Simulation hat Kern sie (`GameWorld::run_controller`), auf der echten Ente kommen sie mit den
ersten Messungen dazu.

## Prüfen

```
CXX=g++ CC=gcc kern/tests/run.sh                 # die Unit-Tests oben
python3 kern/tests/robot_daemon_test.py          # der Daemon auf der virtuellen Ente, auch Laufen
python3 kern/tools/robot_vectors.py <replica>/software/studio > kern/tests/robot_vectors.inc
```
