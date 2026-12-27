# Roboter: die echte Micro Duck in Kern

> Der ganze Weg von den Teilen bis zum Laufen, Schritt für Schritt: [eigene-ente.md](eigene-ente.md).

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

| `solve_imu_mount` | `studio/imu_calib.py` solve (Einbaulage der IMU aus fünf Schritten, alle Regeln und Rückfragen) | `robot_imu_mount_is_the_studios`: 14 Fälle (gerade, verdreht, schief, vertauscht, zu wenig, zu viel, unruhig, umgedreht, grob, nicht verifiziert, schräg) |
| Regler auf der Ente | robotd (Pollen, ins `walker.cpp` der Simulation portiert) | `micro_duck_controller_fed_its_own_sensors_commands_the_same`: gespeist = ungespeist, bitgleich |

Die Texte der Meldungen sind Kerns (englisch, die Oberfläche übersetzt), nicht die chinesischen des Studios.

## Auf der Ente

Einmal auf der Radxa (Radxa-OS oder das Replik-Image), als root:

```
curl -fsSL https://kernengine.de/robot/install.sh | sudo bash -s -- --replace
```

Das holt den arm64-Build aus der CI (`https://kernengine.de/robot/kern_robotd-arm64`; ohne Netz oder mit
`--build`: aus dem Repository gebaut), die Netze des Policy-Sets (Pollens Satz, nach
`/opt/kern-robot/policies`; Laufen, Stehen und Aufstehen trägt der Daemon selbst in sich, Abschnitt
„Laufen“), Kern Studio für den Betrieb ohne Internet – das veröffentlichte, ganz: `robot/studio.txt` nennt jede
Datei, aus der es besteht (der Ordner des Editors mit den Netzen der Micro Duck, dem Modul des Lehrers und dem
Beispielprojekt; daneben die Klassen der Blueprints der eingebauten Level und der Compiler für geänderte
Blueprints), mit ihrer SHA-256. Jede Datei wird gegen ihre Summe geprüft; was die Ente mit dieser Summe schon hat,
wird nicht noch einmal geholt, und was nicht ankommt, nennt der Installer am Ende. Play startet damit auf der Seite
der Ente wie auf kernengine.de –
legt `/etc/kern-robot.conf` an (Servo-Bus: der erste `/dev/ttyUSB*`, sonst `/dev/ttyS3`; `--port` setzt ihn)
legt ein Drop-in des Dienstes beiseite, das dessen Befehl ersetzt (für einen anderen Daemon geschrieben, hält es
diesen vom Start ab; es bleibt unter `/var/lib/kern-robot/set-aside` erhalten),
richtet den Zugang ein (nächster Abschnitt) und startet den Dienst `kern-robotd` (systemd, Neustart bei Absturz). `--replace` stoppt die Dienste der
Replik, die den Bus belegen (`robotd`, `studio`). Die Kalibrierdatei wird gelesen, nie überschrieben.

**Ein Daemon hat die Ente.** Er startet mit dem Board (der Dienst `kern-robotd`) – von Hand ist nichts zu starten.
Der Servo-Bus gehört einem Programm: Zwei, die darauf sprechen, lesen die Antworten des anderen (Ziele am falschen
Servo, Positionen eines anderen). `kern_robotd` hält darum zwei Sperren des Kernels, die mit dem Prozess enden, wie
er auch endet: auf seinem Zustandsordner (`daemon.lock` mit seiner pid) und auf dem seriellen Port (`flock`,
`TIOCEXCL`). Ein zweiter Start endet sofort und sagt, wer die Ente hat und wie man neu startet (Exit 3; der Dienst
versucht es dann nicht wieder und wieder); ein anderes Programm am selben Bus – auch die Messfahrt neben dem
laufenden Dienst – wird abgewiesen. Der Installer beendet einen von Hand gestarteten `kern_robotd`, bevor er den
Dienst startet, und sagt es, wenn der Dienst nicht hochkommt (mit dessen letzten Zeilen).

```
sudo systemctl status kern-robotd      # läuft er?
sudo systemctl restart kern-robotd     # neu starten
journalctl -u kern-robotd -f           # was er sagt
```

### Zugang: ein Link

**Die IMU-Platine und ihr Platz.** Der Daemon liest Servos und IMU-Platine (ID 200) je Takt in einer Sammelabfrage
(Sync-Read, 15 Byte ab Register 56). Platinen unterscheiden sich darin, an welchem Platz der ID-Liste sie antworten:
die Firmware der Replik (Modell 0x4D44, 0.2/1.0) als letzte – als erste antwortete sie 3 von 30 Mal –, die
FT6-Platine (Firmware 6.0, Modell 0.242) nur als erste (auf einer Ente mit HD-1910 gemessen: als erste 30 von 30,
als letzte nie). Am falschen Platz schweigt eine Platine, obwohl sie auf einen Ping antwortet. Der Daemon fragt
darum beim Start beide Plätze ab (je zehnmal), nimmt den, an dem sie antwortet, und sagt es im Protokoll und im
Journal; schweigt die Platine später drei Sekunden lang, fragt er erneut. `kern_robotd --virtual` stellt mit
`KERN_VIRTUAL_IMU=first` bzw. `=last` die eine oder die andere Platine nach.

**Was die Platine antwortet, wird geprüft, bevor es benutzt wird** (`ImuDecoder::decode_reply`). Die Regeln sind die
des Blocks, wie die beiden Firmwares und die FT6-Laufzeit sie haben – für die FT6-Platine (STM32G031 + LSM6DSV16X,
„IMU RevA“, Firmware `FT6_SYNC15_UART_IRQ_v1`: Identität 6.0 / 0.242) aus ihrer Quelle, nicht geschätzt:
kissqy/microduck-kissqy, `microduck-hd1910/firmware/firmware/imu-source/src/ft_imu.c`, `ft_fast_sync.c`,
`README_FT6_SYNC15`, und die Seite des Hosts `duck-control/src/feetech.rs` (`ImuSample::decode`, `is_fresh`).

| Regel | woher |
|---|---|
| 15 Byte von ID 200 ohne Fehler; reserviertes Byte 0; Statusbits 4–7 null | Block; FT6-Host: sonst „unsupported“ |
| Statusbit 0 nicht gesetzt (noch keine Lage) | beide Firmwares |
| Statusbit 1 nicht gesetzt: Die Platine sagt selbst, dass ihre Probe alt ist – FT6: jüngste Quaternion beim Senden älter als 30 ms; Replik: Sensor verloren | `ft_imu_compact_status`; Replik-README |
| Statusbit 2 nicht gesetzt (Fehler: Selbsttest der Replik; FT6 setzt es nie, ihr Host lehnt es ab) | beide |
| Statusbit 3 (fünf oder mehr Proben seit der Abfrage davor) sagt nichts gegen die Daten | FT6: „reader slow“, Diagnose |
| eine Lage, die eine ist: Quaternion nicht null, endlich, nicht länger als eine Einheit | FT6-Firmware meldet null selbst als „nicht bereit“ |
| rechtzeitig gelesen: Die Abfrage, die sie brachte, dauerte höchstens 20 ms – mit den 30 ms der Platine sind die Daten dann höchstens 50 ms alt | FT6-Host: 50-ms-Budget |
| neu auch nach der Uhr dieser Seite: Der Zähler der Proben (Byte 12) stand nicht länger als 30 ms | FT6-Host zählt drei gleiche Abfragen; Kern misst die Zeit |

Die letzte Regel misst Zeit, nicht Abfragen: Die Platine liefert 120 Proben je Sekunde, derselbe Zählerstand bei zwei
Abfragen wenige Millisekunden auseinander (zwei Seiten, ein verspäteter Takt) ist dieselbe Probe und noch neu;
derselbe Stand über 30 ms ist ein Sensor, der steht – was auch immer der Status sagt. Eine Antwort, die eine Regel
bricht, ist keine IMU: Der Zustand zeigt keine Werte, sondern den Grund („IMU-Platine: ihre Daten werden nicht
benutzt – …“), der Regler nimmt die Ente nicht (vor dem Start vier gute Abfragen über 60 ms), ein Takt ohne gültige
Probe fragt das Netz nicht, und eine halbe Sekunde davon beendet den Regler mit dem Grund.

Die virtuelle FT6-Platine (`VirtualImu::be_ft6`, `KERN_VIRTUAL_IMU=first`) ist diese Firmware nach ihrer Quelle:
Identität, Antwort nur als erste ID, die Bereiche, die sie bedient (sonst Fehler 8), der Zähler als unteres Byte einer
Folge mit 120 Schritten je Sekunde, der Status beim Senden berechnet, die Diagnose ab 124. Test:
`robot_virtual_ft6_board_is_the_firmwares_source`; die Regeln für beide Platinen:
`robot_takes_no_imu_data_that_is_not_valid_and_new`, am Daemon `imu_data_is_checked`.

Am Ende gibt der Installer den Link aus, den man am Telefon oder Rechner öffnet – `sudo kern-duck` auf der Ente zeigt
ihn wieder. Der Link ist die Ente selbst: Sie liefert ihr eigenes Kern Studio aus (immer passend zu ihrem Daemon;
ihre Adresse `/` führt in dessen Ordner `/editor/`, damit alles, was neben der Seite liegt, dort gefunden wird), die
Seite weiß, dass sie von einer Ente kommt (der Daemon schreibt es in die Seite, die er ausliefert: `window.kernDuck`),
öffnet das Roboter-Panel und verbindet sich. Es gibt
nichts einzutragen und kein Zertifikat zu bestätigen. Im Viewport steht dabei die Ente in der Simulation (das Level
„Micro Duck“; hat das Gerät ein eigenes Level von der letzten Sitzung, bleibt es bei dem), und am Telefon, wo das Panel
ein Blatt am unteren Rand ist, kommt es aufgeklappt: Karte und Start stehen auf dem Bildschirm.

| Weg | Link | wer darf |
|---|---|---|
| **Tailscale** (Standard, wenn Tailscale auf dem Board läuft; `--tailscale` installiert es und meldet das Board an) | `https://<name>.<tailnet>.ts.net/` | die Geräte des eigenen Tailnets, von überall; kein Schlüssel |
| **im selben Netzwerk** (immer) | `http://<adresse>:8080/`, gesichert mit `#key=<schlüssel>` dahinter | zuerst jeder im Netzwerk; nach „Sichern“ wer den Schlüssel der Ente hat |

- Über Tailscale reicht Tailscale Serve die Geräte des Tailnets an den Daemon weiter (`tailscale serve --bg
  --https=443 http://127.0.0.1:8080`): https mit einem Zertifikat, das jeder Browser kennt. Das Tailnet braucht
  MagicDNS und HTTPS-Zertifikate (Admin-Konsole, DNS). Serviert das Board unter seinem Namen schon etwas anderes,
  bleibt das unangetastet, und die Ente ist im eigenen Netzwerk erreichbar.
- Frisch installiert verlangt die Ente im Netzwerk keinen Schlüssel: Das erste Gerät richtet sie ein, und ein Update
  aus dem Panel sperrt niemanden aus. Das Panel sagt unter Verbindung, dass sie offen ist, und sichert sie mit einem
  Druck auf **Sichern** (`op: "secure"`): Die Ente macht ihren Schlüssel (zwölf Zeichen, `KERN_ROBOT_KEY` in
  `/etc/kern-robot.conf`, nur für root lesbar; nie auf der Kommandozeile), das Gerät, das gesichert hat, behält ihn
  und gibt den Link für weitere Geräte. „Neuer Schlüssel“ macht einen anderen; wer den alten hatte, braucht den
  neuen Link. Ohne den Schlüssel gibt der Daemon einer gesicherten Ente nichts her: keinen Zustand, kein Protokoll, kein Kamerabild, keinen Befehl
  – nur ihren Namen im Tailnet, wenn sie einen hat: Die Seite bietet ihn als „Ohne Schlüssel öffnen“ an.
  Der Link trägt den Schlüssel hinter `#` – das schickt kein Browser an einen Server –, die Seite merkt ihn sich für
  diese Ente und nimmt ihn aus der Adresszeile. Ein Gerät ohne Schlüssel bekommt gesagt, wo der Link steht, und ein
  Feld, in das der Schlüssel oder der ganze Link passt. `sudo kern-duck key` sichert von der Konsole aus.
- **Tailscale aus dem Panel:** Unter Verbindung richtet ein Knopf („Von überall erreichen“) es auf dem Board ein
  (`op: "access"` mit `tailscale`: `kern-duck access-set --tailscale` neben dem Daemon – installiert Tailscale, wenn
  das Board keines hat, und startet Serve). Tailscales eigene Anmeldung ist ein Link; das Panel zeigt ihn, sobald
  Tailscale ihn nennt, und danach den Link der Ente im Tailnet. Scheitert es, steht da, was gesagt wurde.
- Verbindungen vom Board selbst (dort kommt Tailscale Serve an) brauchen keinen Schlüssel.
- Im Panel steht unter Verbindung der Link für ein weiteres Gerät, zum Kopieren.
- Von `https://kernengine.de/editor/` aus geht es weiter wie bisher: Roboter → Adresse (ein `…ts.net`-Name verbindet
  direkt; `<ente>.local` braucht einmal „Der Ente vertrauen“ für ihr eigenes Zertifikat auf Port 8443), oder
  `https://kernengine.de/editor/?robot=<adresse>`.

Ein Befehl auf der Ente, `kern-duck`:

```
sudo kern-duck            # wo die Ente erreichbar ist (die Links) und ob sie läuft
sudo kern-duck restart    # ihren Daemon neu starten (start, stop ebenso)
kern-duck log             # was er sagt
sudo kern-duck update     # Kerns neuesten Stand auf die Ente
sudo kern-duck access [--tailscale | --lan]   # den Zugang neu einrichten
sudo kern-duck key        # neuer Schlüssel
```

Geprüft: `robot_install_test.sh` (der Installer selbst, wie das Board ihn ausführt, in einem System zum Wegwerfen –
in der CI auf dem arm64-Runner: ein von Hand gestarteter Daemon wird beendet, die Dateien, der Schlüssel, Tailscale
Serve, die Links am Ende, `kern-duck`, noch einmal installiert, `--lan`, ein Dienst, der nicht hochkommt; es stehen
ein: die Seite zum Herunterladen, systemd, die Pakete, Tailscale), `robot_daemon_test.py` (Einrichten mit einem
nachgestellten Tailscale, die Links, der Schlüssel aus dem Netzwerk), `robot_panel_e2e.mjs` (die Seite der Ente verbindet sich selbst; ohne Schlüssel, mit eingefügtem Link, mit
dem Link des Installers auf einem neuen Gerät). Nicht geprüft: an der echten Ente und mit einem echten Tailnet.

Ohne Ente: `kern_robotd --virtual --web kern/web --policies kern/third_party/microduck` – derselbe Daemon
auf dem HD-1910-Simulator mit virtueller IMU-Platine.

## Optionale Bewegungssperre für M18

Der normale Daemon startet wie bisher. Die M18-Integration ist für den Prüfstand und bleibt
ohne Konfiguration aus. Sie enthält weder eine Freigabe der Mechanik noch eine autonome Ausfahrt.

- Der überwachte Dienst setzt `KERN_REQUIRE_INTERLOCK=1`. Dann muss `/etc/kern-robot.conf`
  genau eine Zeile `KERN_INTERLOCK_PROFILE=<absoluter Pfad>` und eine Zeile
  `KERN_INTERLOCK_UART=<Gerätepfad unter /dev/>` enthalten. Ohne das Dienstflag kann ein
  fehlendes Profil den normalen Daemon starten. Keine virtuelle Freigabe, kein Konsolenport,
  keine Messfahrt im überwachten Dienst. Ein abweichendes `--port` wird abgewiesen.
- Das Format `INTERLOCK-3` steht in `tests/interlock/microduck.profile`. Diese Testdaten
  enthalten keine gemessene Startpose. Die als Konsole eingetragene Schnittstelle ist gesperrt.
  Der Start braucht eine eingemessene Pose, geprüfte Einheiten, Montage, Nullpunkte und Grenzen
  aller 15 Gelenke sowie die beiden Alpha-Netze aus Dateien. Die Simulation ersetzt das Einmessen
  nicht. Die manuelle Kalibrierung läuft getrennt vom überwachten Betrieb.
- Der externe Supervisor erneuert die Freigabedatei atomar. Die Frist in Sekunden auf
  CLOCK_MONOTONIC darf höchstens 0,751 s in der Zukunft liegen. Nur `RUN <Frist>` lässt
  anfahren. Studio kann mit `pad` oder `walk` Achsen bis ±0,30 anfordern. Nach 200 ms ohne
  Erneuerung gehen die Achsen beim nächsten Takt auf null. Die Rückmeldung verwendet den
  letzten gemeinsamen Sensorwert mit Zeitangabe und löst keine zusätzliche Busabfrage aus.
- `SIT <Frist> <16 kleine Hexzeichen>` verriegelt das Hinsetzen. Die Sitzbestätigung gilt
  für genau diese Kennung. EXIT erlaubt keine manuelle Fahrt. Ein abgelaufenes oder
  unlesbares Token stoppt die Regelung. Der Dienst benötigt systemd-Benachrichtigungen
  und einen unabhängigen Watchdog. Es gibt keinen automatischen Neustart im Daemon.
- Rückgabewert 4 kennzeichnet eine abgewiesene Konfiguration, 5 einen abgelehnten Reglerstart
  und 6 das Ende des überwachten Laufs. Vor einem erneuten Start die Ursache prüfen.
  Die Software ersetzt keine elektrische Schutzschaltung.

Prüfen ohne Hardware aus dem Repository mit `sh kern/tests/interlock/test.sh` oder
`python3 kern/tests/robot_daemon_test.py` für den ganzen virtuellen Daemon.

## Der erste Start

Das Panel beginnt mit **Erster Start**: die Schritte vom nackten Board bis zur laufenden Ente, in der
Reihenfolge, in der man sie tut. Was erledigt ist, hat seinen Haken – von selbst, aus dem, was die Ente erlebt
hat (`onboarding.json`, Kalibrierdatei); der nächste offene Schritt ist hervorgehoben, sagt in einem Satz, was
zu tun ist, und *Öffnen* bringt zum Abschnitt des Panels, der es tut.

1. **Kern auf der Ente installieren** – der Befehl von oben zum Kopieren (solange keine Ente verbunden ist).
2. **Mit der Ente verbinden** – den Link öffnen, den der Installer ausgibt (Abschnitt „Zugang“).
3. **Servo-Nullpunkte**, 4. **IMU-Einbaulage** und 5. **Bewegung freigegeben**: alles drei macht „Kalibrieren“, Gelenk für Gelenk mit einem Bild ([kalibrieren.md](kalibrieren.md)).
   6. **Gamepad** (optional: hält die anderen nie auf), 7. **Not-Aus ausprobiert** (*Alle loslassen*),
   8. **Gestanden** (3 s auf Kerns Regler), 9. **Ein paar Schritte gelaufen** (5 s) – die Checkliste des Daemons.
10. **Gewogen** – die Anzeige der Waage (kg, 0,5 bis 1,5; `weight`). Daneben steht, wofür das Laufnetz
    trainiert ist (`robot_mass_kg` aus seiner Datei: 0,82 kg), was eine Ente mit HD-1910-Servos wiegt
    (das Profil: 0,782 bis 0,82 kg) und der Unterschied in Gramm und Prozent. Beurteilt wird hier nichts:
    Ob ein Netz ein anderes Gewicht trägt, prüft der Lehrer (`kern_lehrer --eval NETZ --profil hd1910 --masse KG`).
11. **Einen Servo vermessen** (optional, am Prüfstand) – die Messfahrt unten, noch von der Kommandozeile.

Test: `kern/tests/e2e/robot_panel_e2e.mjs` geht den ersten Start im Browser gegen `kern_robotd --virtual`
durch (in der CI im Job e2e), `robot_daemon_test.py` prüft das Gewicht am Daemon.

## Das Panel

Ganz oben steht **die Karte**: die Ente in einem Satz – verbunden oder nicht, Akku, was sie gerade tut (steht still,
steht auf, steht bereit, läuft, gefallen, hochgehoben, alles losgelassen, Akku leer) oder worauf sie wartet (erst
einrichten) – und drei Knöpfe:

- **Start**: Die Ente steht auf und steht auf Kerns Regler, bereit zu laufen. Es ist ein Schritt des Daemons, auch nach
  „Alle loslassen“: Erst wenn alles geprüft ist, bekommt ein Servo Strom. Was vorher fehlt, sagt der Daemon
  (`start_open`), und so lange ist der Knopf aus.
- **Stopp**: Der Regler lässt los, die Ente bleibt stehen, wo sie ist.
- **Alle loslassen**: alle Servos sofort frei – der Not-Aus.

Am Telefon hat das ausgeklappte Panel die ganze Fläche; zugeklappt (der Pfeil in seinem Kopf) ist die Bühne wieder da.
Unter der Karte stehen „Kalibrieren“ (öffnet sie auf dem ganzen Bildschirm), „Nullstellung halten“ und „Stehposition halten“.
Die Karte bleibt am oberen Rand des Panels stehen, wie weit man auch scrollt: Stopp und Alle loslassen sind immer
unter dem Finger. Solange der Regler die Ente hat, trägt sie einen **Stick**: ziehen – die Ente läuft (hoch und
runter: vor und zurück) und dreht (links, rechts); loslassen – sie steht. Der Stick ist das Gamepad der Seite
(Befehl `pad`, zehnmal je Sekunde, solange er gehalten wird): Eine Seite, die nichts mehr schickt, lässt nach einer
halben Sekunde los. Die Schieber unter „Laufen“ sind für feste Geschwindigkeiten: Die Seite sagt sie alle 150 ms neu
(Befehl `walk` mit `twist`; er gilt 500 ms, `twist_ms`). Wechselt sie in den Hintergrund, gehen sie auf 0.

**Ein Gerät steuert.** Die Wahrheit über die Ente ist ihr Daemon, der Ort, sie zu starten und zu stoppen, diese
Karte – auf jedem Gerät dieselbe, ob über den Link der Ente oder über kernengine.de. Die Steuerung hat genau eine
Verbindung: die erste, die etwas verlangt, das die Ente bewegt oder ändert. Jede andere liest alles, darf stoppen
(Stopp, Alle loslassen) und sonst nichts; ihre Karte sagt „Ein anderes Gerät steuert die Ente“ und hat einen Knopf
**Übernehmen**. Wer übernimmt, bekommt eine stehende Ente: Was das Gerät davor befohlen hat, endet damit. Ebenso,
wenn das steuernde Gerät weg ist (Seite zu, Netz verloren): Die Steuerung ist frei, die Ente steht – sie bleibt auf
ihrem Regler. Das Gamepad am Board gehört zur Ente und fährt sie wie bisher. Kalibriert sie sich gerade, macht sie
dabei weiter – eine neu geladene Seite sieht, wie weit sie ist; stoppen darf es jedes Gerät.

Darunter stehen die Abschnitte für den Alltag mit einer eingerichteten Ente – Erster Start, Verbindung, Laufen,
Gamepad, Kamera, Ton, Strom. Alles zum Einrichten und Hineinsehen (Servos, Nullpunkte, IMU, Register,
WLAN, Protokoll …) wartet hinter einem Knopf, **Einrichten und Werkzeuge**; ein Schritt des ersten Starts, der eines
davon braucht, öffnet es selbst. Ob die Ente läuft oder nur steht, sagt der Daemon mit (`commanded`:
unter velstand läuft und steht ein Netz, `driving` heißt beide Male `walk`).

- **Verbindung**: Adresse, Vertrauen (https), Akku (Mittel der Servospannungen, 6,6 V leer – 8,2 V voll wie
  `duck-control/src/model.rs`).
- **Servos**: 15 Zeilen in Pollens Reihenfolge (Winkel in Modell-Grad, Rohwert, °C, V, mA, Alarm-Bits),
  je Servo Halten/Loslassen, ±20 Schritte, Richtung ±; *Alle halten* (Ziel erst auf die aktuelle
  Stellung, Gains des Hauptprogramms P5 D0 Limit 1000), *Alle loslassen* (gesperrt bis wieder gehalten
  wird), *Stopp*, *Lebendigkeit* (die Kopf-Gesten des Studios mit ihren Gewichten), *Scannen*,
  *Timing-Test* (200 Sync-Reads), IMU-Anzeige.
- **Neue Servos (IDs)**: Suche 0–253; ein neuer Servo (ab Werk ID 1) bekommt die ID seines Platzes
  (10–14 rechtes Bein, 20–24 linkes Bein, 30–34 Hals/Kopf/Schnabel). 200 ist die IMU-Platine und wird nie
  vergeben; eine belegte ID wird abgelehnt.
- **Posen**: die offiziellen Keyframes (Falten mit 88° am Knie), sanft (Rampe der Servos) oder gestreamt.
  Jeder Winkel geht durch die Kalibrierdatei (`zero_raw`, `direction`), genau wie die Ziele des Reglers:
  Die Pose „Null“ ist die Haltung, die der Regler als 0 liest, auch wenn ein Nullpunkt nicht bei 2048 liegt
  (vorher rechneten die Posen mit festem 2048, Test `robot_official_poses_stand_where_the_controller_reads_them`);
  gespeicherte Posen wie im Studio (`servo-posen/*.json`, Löschen in den Papierkorb), die nach einer
  Nullpunkt-Kalibrierung mitwandern.
- **Nullpunkt-Kalibrierung** (Werkzeug; der normale Weg ist „Kalibrieren“): Auswahl, Vorschau (über 30° wird nachgefragt), Sicherung, 0x0B mit Rückfall
  auf Register 31 und Ausgleich des Herabhängens, danach halten; Kalibrierdatei (`zero_raw 2048`,
  `calibrated true`) und gespeicherte Posen ziehen mit. Rückgängig schreibt die Offsets zurück.
- **IMU-Einbaulage**: die fünf Schritte des Studios (ruhig, vor, zurück, links, rechts – oder grob:
  gehalten, ruhig und vor), aufgenommen mit 10 Hz auf der Ente, berechnet wie `imu_calib.py` (Test
  `robot_imu_mount_is_the_studios`), Rückfragen zum Abhaken, dann in die Kalibrierdatei
  (`imu_mount_quat`, `imu_mount_verified`).
- **Laufen (Kern-Regler)**: siehe unten; Schieberegler, Bewegungen (Sitzen/Stehen, Aufheben, Kicks, Rolle,
  Sprung), Kopf, Schnabel, Quaken, Gamepad (Gamepad-API, Tastenbelegung des Roboter-Pads).
- **Lehrer**: Puppe folgt der Ente (`trainerMirror`) → von Hand posieren → *+ Keyframe*; Ente übernimmt die
  Pose der Puppe; die gelernten Netze des Levels gehen auf die Ente (`motions/<name>.onnx`) und laufen dort
  als ihre Bewegungen.
- **Zwilling, live** (`op: "twin"`, `on`): Solange eine Verbindung es verlangt, schickt der Daemon ihr jeden Takt
  des Reglers als eine Nachricht `{t: "twin", tick, ms, driving, joint[14], speed[14], target[14], gain,
  quat[4], gyro[3], volts, obs[61], act[14]}` – was die Ente gemessen hat (Gelenke und Geschwindigkeiten im Modell,
  Lage Rumpf → Welt als [w x y z], Drehrate), was der Regler sah und was er befahl (`gain`: das P der Servos als
  Anteil des laufenden – 1 im Lauf, weicher, während die Ente fällt oder in eine Pose geführt wird). `obs` und `act` sind die Zahlen des
  Roboter-Logs (Test: Zeile für Zeile dieselben) und fehlen in jedem Takt, in dem kein Netz lief (die erste Sekunde, ein Sturz, eine Pose, die Pause in der Hand).
  Kein CSV, keine Datei: Kern Studio stellt die Takte der Simulation gegenüber, während die Ente läuft. Eine
  Verbindung, die nicht mitkommt, überspringt Takte (`tick` zeigt es).
- **Roboter-Log (digitaler Zwilling)**: je Takt 61 Beobachtungen und 14 Aktionen als CSV
  (`lehrer::RobotLog`) für den Abgleich mit der Simulation (`docs/kalibrierung.md`). Aufgezeichnet werden nur Takte, in
  denen ein Netz lief (nicht: schlaff, in eine Pose geführt, gehalten), und die letzten zehn Minuten (30 000 Takte);
  ältere fallen heraus, `dropped` nennt ihre Zahl.
- **Register**: alle 62 Register 0–86 mit Namen, Bereich und Warnungen (ID, Baudrate, Antwortstufe,
  Winkelgrenzen, Schutzbedingungen, Modus, Drehmoment), Schreiben mit EEPROM-Entsperren, Neustart 0x08.
- **Kalibrierdatei**: Die Datei wird als das TOML gelesen, das sie ist – in welcher Form eine Laufzeit sie auch
  geschrieben hat: Blöcke `[[joints]]` (Kern, das Studio des Nachbaus) oder eine Zeile `"joints" = [{ … }, …]` mit
  Schlüsseln in Anführungszeichen (die Auslieferung der FT6-Laufzeit, `hd1910-calibration.robot.toml`), mit Tabellen
  anderer Laufzeiten, Listen über mehrere Zeilen, `\r\n`. Geschrieben wird Kerns Form. Drei Fälle, und der Daemon sagt,
  welcher gilt (`hello`: `calibration`, `calibration_unread`; oben im Panel, rot, wenn die Datei nicht gelesen ist):
  - gelesen – sie ist die Kalibrierung;
  - keine Datei – eine neue Ente: die Werkskalibrierung (2048, −1, nichts kalibriert), die erste Kalibrierung legt sie an;
  - **da, aber nicht lesbar** (nicht zu öffnen, kein TOML, nicht 15 Gelenke in Pollens Reihenfolge): Der Daemon nennt
    den Grund mit Zeile oder Gelenk. Solange bewegt er nichts nach Werkswerten (Posen, Modellwinkel, Regler: abgelehnt
    mit dem Grund – nicht mit „nicht freigegeben“) und schreibt nichts über die Datei (Nullpunkte, Richtung,
    Einbaulage: abgelehnt). Der Abschnitt zeigt die Datei, wie sie ist; dort repariert und gespeichert, gilt sie.
  Lehnt der Regler ab, weil die gelesene Datei Bewegung nicht erlaubt, nennt er, welcher Eintrag false ist und in
  welcher Datei. Tests: `robot_calibration_reads_and_writes_as_the_replica` (beide Formen, was abgelehnt wird),
  `robot_daemon_test.py` `calibration_files` (am Daemon mit einem Pseudo-Terminal als Bus: dort schreibt er).
- **Protokoll** (was jede Operation getan hat).

## System

Was das Replik-Studio außer den Servos auf dem Linux der Ente tut, macht `kern_robotd` selbst
(`tools/robotd_system.h`; jedes fremde Programm ohne Shell, mit Zeitlimit):

- **Übersicht** (onboard.py): Name, Adressen, Laufzeit, Last, CPU-Temperatur und -Takt, Speicher, Build;
  die Start-Checkliste (Nullpunkte, IMU, für die Laufzeit freigegeben, Gamepad, Not-Aus ausprobiert,
  gestanden, gelaufen) aus Kalibrierdatei und dem, was die Ente erlebt hat.
- **Akku** (battery.py): je Sekunde die getrimmten Servospannungen, die Ruhe-Tabelle eines 2S-Li-Ion-Packs,
  in Ruhe der Median der letzten 30 s, unter Last grob. Anders als im Studio bleibt es nicht bei der Warnung:
  Unter 6,6 V in Ruhe (das „leer“ der Anzeige) nimmt der Regler die Ente nicht („the battery is empty“), und
  liegt die Spannung beim Laufen eine Sekunde lang unter 6,0 V, endet das Laufen und die Ente hält, wo sie ist.
  6,0 V ist das Wenigste, was der Akku im Servomodell unter Last gibt (`ServoMotor::vin_min`): Darunter drücken
  die Servos schwächer als bei jeder Ente im Training, und ein Pack ohne Schutzplatine wird tiefentladen. Ein
  kürzerer Einbruch (die Stromspitze beim Aufstehen) geht durch.
- **WLAN und Hotspot** (net.py): über NetworkManager (`nmcli`): Status, Suche, Verbinden (Name 1–32 Bytes,
  Passwort 8–63 Zeichen oder 64 Hex), Vergessen, eigener Hotspot (10.42.0.1). Ein Passwort taucht nie in
  einer Meldung auf.
- **SSH-Schlüssel** (sshkeys.py): `authorized_keys` des Board-Benutzers, eine Zeile je Schlüssel, keine
  Optionen, Fingerabdrücke wie `ssh-keygen -l` (SHA256).
- **Steif prüfen**, direkt unter der Karte (Chris, 25.12.2026: „bevor man auf Start drückt … vorher steif
  prüfen“): „Nullstellung halten“ und „Stehposition halten“ fahren die Ente langsam dorthin (höchstens 40° je Sekunde) und
  halten sie nur mit den Servos, ohne Regler und Netz (`op: "hold_pose"`). Stopp hält sie unterwegs an. Bleibt ein Gelenk
  mehr als 3° daneben, nennt die Karte es. Ohne 15 gesetzte Nullpunkte fährt eine echte Ente in keine Stellung. In der
  Nullstellung hält man sie leicht am Kopf, dort kippt sie nach vorn. Passt dort nur ein Gelenk nicht, stellt „Ein Gelenk
  nachstellen“ allein dieses neu ein (`guide`, `do: "fix"`, docs/kalibrieren.md). Ob ein Nullpunkt stimmt, sieht nur das Auge: Der
  Servo misst gegen seinen eigenen Nullpunkt.
- **Updates**: auf der Karte ganz oben (Chris, 25.12.2026: weit unten übersieht man sie). Dort steht die Version der
  Ente; gibt es eine neuere, stehen beide da („Installiert: Version …“, „Neu: Version …“) und der Knopf *Update
  installieren*. Die Version ist eine Zahl, die mit jedem Merge nach `main` um eins wächst, dazu der Tag
  (`kern/tools/build_version.sh`; dieselbe in `editor/build.json` und im Daemon, `kern_robotd --version`).
  - Was installiert ist, sagt der laufende Daemon selbst, nicht die Dateien neben ihm. Der Installer holt die Dateien
    des Studios, bevor er den Daemon neu startet – beim ersten Mal über 100 MB –, und `build.json` kam als erste: Das
    Panel meldete „aktuell“, während noch der alte Daemon lief, und „Kalibrieren“ war ihm unbekannt (an Chris' Ente,
    25.12.2026). `build.json` kommt jetzt als letzte.
  - Was veröffentlicht ist, fragt die Seite selbst ab. Der Daemon holt dafür nichts: Er wartete darauf bis zu 20 s, und
    so lange stünde sein Regler.
  - Installiert wird als eigene systemd-Einheit (`update_apply`), nie unter einer Ente, die auf ihrem Regler steht oder
    sich kalibriert. Solange es läuft, startet die Ente nicht, und die Karte sagt es (`update_state`); danach verbindet
    sich das Panel selbst. Scheitert es, steht der letzte Satz des Installers da.
  - Kennt der Daemon einen Befehl der Seite nicht (die Seite von kernengine.de ist neuer als die Ente), sagt das Panel,
    dass das Update fehlt.
  Neu geladen werden muss dafür nichts: Das Panel sucht jede Minute und beim Zurückkommen nach einer neuen Version,
  verbindet sich nach dem Update von selbst, und die Seite holt ihre eigene neue Version, sobald die Ente sie gerade
  nicht braucht (kein Laufen, keine Kalibrierung, kein Update).
- **Kamera**: ein Standbild (`/robot/camera.jpg`, `rpicam-still` oder `ffmpeg` mit v4l2, `--camera`).
- **Lautsprecher und Mikrofon**: die Stimme der Ente aus Kerns `audio/duck_voice` (Pollens Synthesizer),
  Sprache über `espeak-ng`, Mikrofonpegel (ALSA, `--audio`).
- **KI**: jeder OpenAI-kompatible Endpunkt (z. B. mag), die Ente als Werkzeuge (laufen, schauen,
  Bewegungen, quaken), auf Wunsch mit Kamerabild und gesprochener Antwort. Der Schlüssel bleibt auf der Ente.
- **Strom**: Herunterfahren und Neustart – am Regler setzt sich die Ente erst hin.
- **Gamepad an der Ente** (padd / btd): ein Bluetooth-Pad über BlueZ (`bluetoothctl`) suchen, koppeln,
  vertrauen, verbinden; gelesen als `/dev/input/js*` und als Pad-Eingabe in den Regler gegeben (A
  sitzen/stehen, B aufheben, LB/RB Kicks, Y Rolle, X Schnabel, LT Piepsen, RT Wheee, Back Sprung) – die
  Ente läuft ohne Handy.

Nicht übernommen: die cloud-gebundene Sprachausgabe des Studios (Doubao TTS) und seine Telefon-Brücke;
Kern nutzt dafür `espeak-ng` und den Browser.

## Laufen

Die echte Ente läuft auf **demselben Regler wie die Simulation**: `kern_robotd` hält eine kopflose Welt
mit einer Micro Duck, deren Regler (`GameWorld`, robotd portiert in `walker.cpp`) je 50-Hz-Takt die echten
Sensoren bekommt (`GameWorld::set_walker_feed`: Lage und Gyro der IMU-Platine, 14 Encoder, ihre
Geschwindigkeiten) statt der simulierten. Was er kommandiert (`walker_output`: 14 Ziele, Schnabel,
Firmware-Gain), geht als ein Sync-Write an die Servos; der Gain als P des HD-1910 (Lauf-P des
Hauptprogramms, die anderen anteilig wie `bus_feetech.rs`: 200 → P, 50 → P/4). Damit gelten auf der Ente:
das Policy-Set (velstand, alpha, Sitzen/Aufstehen, Aufheben, Kicks, Rolle, Sprung, die Bewegungen des
Lehrers), die Pause beim Hochheben (der CNN-Detektor), die Antwort auf einen Sturz (schlaff, Landung,
zurück in die Pose, Aufsteh-Wache; sind deren Versuche verbraucht, wartet sie auf Start), Kopf- und Körperbefehle,
Pad-Tasten. Die Autonomie der Simulation gibt es hier nicht: Sie weicht nach dem Abstandssensor aus, und den rechnet der
Regler in seiner eigenen, leeren Welt – die Wände des Zimmers stehen nicht darin (`autonomous` lehnt der Daemon ab).

### Schutz

Zwei Prüfungen des Stacks (26.12.2026) haben die Stellen gezeigt, an denen eine steife oder laufende Ente ohne Aufsicht
blieb. Seitdem gilt für alles, was die Servos hält – Regler, steife Pose, Kalibrierung, Servotabelle, Posen:

| Was passiert | Was der Daemon tut |
|---|---|
| Akku eine Sekunde unter 6,0 V unter Last | alles loslassen |
| Ein haltender Servo antwortet eine Sekunde nicht (am Regler: eine halbe) | alles loslassen |
| Ohne Regler: Ein haltender Servo meldet eine Sekunde lang zu viel Strom oder Überlast | nur er gibt nach und hält dort, wo er steht; die anderen halten, eine Kalibrierung geht weiter. Beim dritten Mal in 30 s: alles loslassen |
| Ein haltender Servo meldet eine Sekunde lang zu heiß; am Regler auch zu viel Strom oder überlastet, ein Fehler des Encoders eine halbe Sekunde | alles loslassen; mit einem gemeldeten Fehler auch kein Start |
| Der Regler stand eine halbe Sekunde still | alles loslassen |
| Drei Sekunden unter 40 Takten | Regler aus, sie hält |
| Aufstehen misslingt, alle Versuche verbraucht | Regler aus, sie hält; weiter geht es nur mit Start |
| Niemand erneuert den Fahrbefehl 0,5 s lang | sie steht |
| Der Daemon wird beendet (Dienst gestoppt, Board fährt herunter) | alles loslassen |

- **Zu viel Strom ist keine Stromspitze:** Der HD-1910 meldet es erst, wenn der Strom rund zwei Sekunden am Stück über seiner
  Grenze liegt, und schaltet seine Leistung dann selbst ab; ein neues Ziel löscht die Meldung (Datenblatt, 7-11). Darum bekommt
  er sein Ziel dort, wo er steht (`ease`).
- **Alle loslassen** gilt allen 15 Servos, gleich was die letzte Suche fand, und wird zurückgelesen. Wer es nicht
  bestätigt, wird genannt (`release_open`) und bekommt es weiter gesagt, bis er es bestätigt.
- **Fest und frei ist, was der Servo zurückmeldet**, nicht, was ihm gesagt wurde (Register 40; der Bus verliert ab und zu
  ein Paket). Jedes Festmachen und Loslassen wird zurückgelesen und bis zu dreimal gesagt (`ServoOps::hold`, `free`). Lässt
  bei der Kalibrierung ein Gelenk nicht los, wird es niemandem zum Drehen gegeben: Sie endet und nennt den Servo. Wird für
  eine steife Stellung eines nicht fest, hält keines.
- **Ein Gelenk, das fest wird, bleibt, wo es ist** (`ServoOps::one_turn`, `hold`): Mitgezählte Umdrehungen werden vorher
  vergessen, was von selbst losläuft, wird sofort losgelassen (docs/kalibrieren.md). Gilt für Kalibrieren, Stellungen,
  „Alle halten“ und Start.
- **Nichts bekommt Strom, bevor geprüft ist:** Kalibrierung, IMU, alle Servos, Akku, das Netz (Form, Aufgabe, für
  HD-1910 trainiert). Beim Einschalten bekommt jeder Servo sein Ziel dort, wo er steht, zurückgelesen; nimmt einer es
  nicht an, hält keiner. Dieselbe Sperre gilt für jeden Weg, der nach der Kalibrierung bewegt.
- **Eine Sache bewegt sie.** Der Regler beendet Lebendigkeit und Posen; geführt schaltet nur die Kalibrierung Servos.
- **Kein Update unter einer steifen Ente:** erst hinlegen und loslassen.
- **Gelenke bleiben in ihrem Bereich**, auch wenn die Kalibrierdatei keinen nennt: Dann gilt der des Modells.
- **Der Takt wartet auf nichts.** Programme wie WLAN, Update oder KI laufen daneben, und ein verspäteter Takt wird nicht
  nachgeholt.

Die Fehlerbits (Register 65, in jeder Antwort) sind die aus Feetechs Speichertabelle der ST-Serie: 1 Spannung,
2 Encoder, 4 Temperatur, 8 Strom, 32 Last. Die Spannung zählt nicht mit, denn sie hängt an Grenzen im Servo; den Akku
beurteilt der Daemon nach der gemessenen Spannung. An einer echten HD-1910 ist kein Fehlerbit ausgelöst worden.

**Was das nicht kann:** Hängt das ganze Board, lässt niemand los. Dagegen hilft nur ein Schalter in der Akkuleitung.
Geprüft ist alles an der virtuellen Ente (`robot_daemon_test.py`: `lets_go_for_safety`, `audited`,
`one_thing_moves_it`) und am nachgestellten Bus (`robot_cases.h`), nichts davon an der echten.

**Die Schritte „gestanden“ und „gelaufen“** des ersten Starts sind Nachweise: drei Sekunden am Stück aufrecht unter dem
Netz; fünf Sekunden am Stück gefahren, aufrecht, und die Beine schreiten – nach dem, was die Servos messen. Simuliert
legen die zehn Beingelenke zusammen im Stand höchstens 0,04 rad/s zurück, beim Drehen 11, beim Gehen 18; die Grenze ist 3.
Bei 0,15 m/s Vorgabe steht das eingebaute velstand noch: Zum Laufen den Schieber ganz aufziehen (0,3).

**Das Tempo des Reglers.** Trainiert ist mit 50 Hz, ein Takt je 20 ms. Der Daemon misst es selbst, auf dem
Rechner der Ente (`keep_pace`): je Sekunde die Takte und wie lange einer brauchte (Sensoren lesen, Netz und
Welt rechnen, Ziele schreiben). `state` sagt es (`tick_hz`, `tick_ms`, `tick_worst_ms`, `slow_seconds`), das
Panel zeigt es unter „Laufen“ („50 Hz, 6,4 ms a tick (slowest 8,5)“), und eine Sekunde unter 48 Takten oder mit
einem Takt über 20 ms steht als Warnung im Protokoll (höchstens alle 10 s): Die Ente läuft dann schlechter, als
sie trainiert wurde. Gemessen 19.12.2026 auf der virtuellen Ente (Xeon 2,1 GHz, ein Kern): 50 Hz, 6,4 ms je
Takt, der langsamste 8,5 ms; 93 % davon rechnete Box3D an der Welt des Reglers (callgrind), deren Ente sich gar
nicht bewegen muss – ihr Regler liest die echte. Seitdem bewegt sie keinen Körper mehr
(`GameWorld::set_controllers_only`: Regler ja, Servokräfte und Physik nein), und der Regler kommandiert dasselbe:
Test `micro_duck_controller_fed_in_a_world_that_only_controls_commands_the_same` (800 Takte mit Stehen, Laufen,
Sturz, Aufstehen, Sitzen; Pollens velstand, Kerns velstand und alpha für HD-1910: Unterschied 0). Ein Takt jetzt:
0,5 ms, der langsamste 0,8 ms. Auf der Radxa Zero 3W ist es nicht gemessen – das Panel zeigt es beim ersten
Stehen.

**Aktionsskala und Tiefpass.** Pollens Daemon fährt Pollens Netze auf Pollens Roboter mit Aktionsskala
0,9 und einem Tiefpass auf den Zielen (Kopf 0,5, Beine 0,7) – so auch hier, für Pollens Netze. Ein
Netz aus Kerns Lehrer (seine Datei sagt es: Metadatum `lehrer`) – das Laufen, das Aufstehen, eine eigene Bewegung –
läuft auf der Ente, **wie es trainiert wurde**: Skala 1, kein Filter. Der Zwilling trainiert, was der Roboter fährt; ein Filter, den
das Netz nie gesehen hat, verändert den gelernten Gang (die Erbauer der Replik haben es an ihren
HD-1910-Enten gemessen: bei Skala 0,83 streckt sich das Standbein nicht mehr). Test
`micro_duck_runs_a_lehrers_network_on_the_robot_as_it_was_trained` und
`micro_duck_stands_up_on_the_robot_as_the_lehrer_trained_it` (bis 26.12.2026 lief `alpha_stand` mit dem Tiefpass). Beim Start des Reglers meldet der
Daemon, für welche Servos das Netz trainiert ist (`servo`: `hd1910`), und warnt bei einem Netz für
andere Servos. Der Test `micro_duck_controller_fed_its_own_sensors_commands_the_same`
zeigt: mit den eigenen Messwerten gespeist kommandiert der Regler bitgleich wie ungespeist (300 Takte,
Abweichung 0).

**Voreinstellung ist die Gangart alpha** (seit 27.12.2026, wie bei der simulierten Ente: docs/walker.md, „Eine Ente,
überall“): ein Netz läuft, das andere steht und steht auf, dieses mit dem schweren Kopf der gebauten Ente trainiert
(`standup_hd1910_heavy.onnx`). Die andere Gangart, velstand, ist ein Netz für alles; mit einem Kopf ab etwa 380 g kippt es in
der Simulation nach hinten (docs/eigene-ente.md). Eine im Panel gewählte Gangart bleibt. Alle drei Netze trägt `kern_robotd`
in sich: `tools/kern_robotd_networks.S` liest beim Bauen `kern/policies/velocity_hd1910.onnx`,
`standup_hd1910_heavy.onnx` und `velstand_hd1910.onnx`, dieselben Dateien, auf denen die simulierte Ente läuft; eine
zweite Kopie gibt es nicht. Auch mit leerem `--policies` läuft die Ente, steht und steht auf.

| Netz | Gangart | Was unter `--policies` Vorrang hat | sonst |
|---|---|---|---|
| `velstand.onnx` (Laufen, Stehen, Aufstehen) | velstand | eine Datei, die Kerns Lehrer trainiert hat (Metadatum `lehrer`) | das eingebaute HD-1910-Netz |
| `alpha_walking.onnx` (Laufen) | alpha | eine Datei, die Kerns Lehrer trainiert hat | das eingebaute HD-1910-Netz |
| `alpha_stand.onnx` (Stehen, Aufstehen) | alpha | eine Datei, die Kerns Lehrer trainiert hat | das eingebaute HD-1910-Netz |

Pollens `velstand.onnx`, `alpha_walking.onnx` und `alpha_stand.onnx` gehören zu Pollens Satz und liegen mit
ihm unter `--policies`; sie sind für XL330 trainiert und ersetzen die eingebauten Netze nicht (der Daemon
sagt es beim Start im Protokoll, die Operation `policy` lehnt es ab). `hello` nennt Gangart und Herkunft:
`gait`, dazu `velstand`, `alpha_walking` und `alpha_stand` mit `file` oder `builtin`.

Ein neueres Netz kommt unter seinem Namen auf die Ente: per Knopf aus dem Lehrer oder als Datei im Panel (Operation `policy`; ohne `file` an die Stelle, für die es trainiert ist,
gespeichert unter `--policies`; der Regler läuft sofort darauf) oder als Datei (docs/eigene-ente.md,
Schritt 9). Die Gangart wählt das Feld „Gangart“ (Operation `gait`); der Daemon
merkt sie sich über einen Neustart (`gait` im Zustandsordner). Die Pause beim Hochheben (Feld „Pause beim Hochheben“, Operation
`pickup`: `auto`, `on`, `off`) ist auf `auto` unter velstand immer an – gemessen: sie hielt keinen von 40
Läufen an, und ohne sie schwingen die Beine der hochgehobenen Ente 1,37 rad. Unter alpha ist sie an, solange
das Aufsteh-Netz die Ente hat, und aus, solange das Laufnetz des Lehrers läuft (das hielt sie in 8 von 40
Läufen an; docs/walker.md, „In der Hand“). Der Daemon sagt es beim Start des Reglers im Protokoll.

Vor dem Regler: Beschleunigung und Laufgeschwindigkeit der Servos frei (eine abgebrochene
Posen-Fahrt lässt ihre Rampe sonst in den Servos stehen, und der Regler schreibt nur Ziele), Arm wie
das Hauptprogramm (P 5, D 0, Limit 1000 – das Modell des Servos rechnet mit genau diesem P und ohne D),
eine Sekunde Aufrichten in die Grundpose, IMU bereit. Liegt sie beim Start, entfällt das Aufrichten: Es würde Beine und
Kopf gegen den Boden drücken. Das Netz übernimmt sie, wie sie liegt (docs/walker.md, „Start im Liegen“).
Gesperrt, solange die Kalibrierdatei nicht `motion_enabled = true` und `imu_mount_verified = true` sagt –
dieselbe Sperre wie bei der Replik.

## Messfahrt (ein Servo für BAM)

Ein Servomodell wie das des XL330 entsteht aus Messfahrten: ein Servo mit einem Pendelarm und bekannter
Masse, entlang fester Bahnen gefahren, Stellung, Geschwindigkeit und Spannung mitgeschrieben. Rhobans
BAM (`github.com/Rhoban/bam` @ `62bd8ce`, dasselbe, gegen das Kern den XL330 prüft) passt daraus die
Zahlen des Modells an. Kern fährt diese Messfahrt selbst, auf seinem eigenen Bus:

```
systemctl stop kern-robotd        # (der Dienst hält sonst den Bus)
kern_robotd --messfahrt --id 1 --masse 0.2 --laenge 0.1 --logs messfahrten --trajektorie alle [--kp 32] [--vin 7.4] [--armmasse 0.01] [--null 2048]
```

  Gelesen wird das erste von `/dev/input/js0` bis `js3`; `KERN_ROBOT_PAD` in `/etc/kern-robot.conf` nennt ein
  anderes Gerät oder mit `none` keines. Was dort gelesen wird, fährt die Ente: Etwas, das sich als Joystick meldet
  und in Ruhe nicht in der Mitte steht, lässt sie ab Start laufen.
- **Aufbau:** ein Servo allein am Bus (`--id`), ein Arm, am Ende die Masse (`--masse` kg, Abstand zur
  Achse `--laenge` m, Eigenmasse des Arms `--armmasse`). Winkel 0 ist der senkrecht hängende Arm, bei
  der Rohstellung `--null` (2048 = Mitte). Gefahren wird ±90° und mehr: Der Arm braucht Platz.
- **Die Bahnen** sind BAMs (`bam/trajectory.py`): `lift_and_drop` (hochheben, Drehmoment aus, fallen
  lassen), `sin_time_square` (immer schneller), `up_and_down` (langsam hoch und zurück), `sin_sin`
  (viele Frequenzen), `nothing` (ohne Drehmoment) – und `brutal`: eine Vierteldrehung auf einen Schlag
  (π/2 zwischen 1,5 s und 4 s), BAMs eigene Bahn aus `0639780`, die `bam/trajectory.py` bei `62bd8ce`
  nicht mehr hat, `all_record.py` aber weiter nennt. Nur sie hält den Servo an der Grenze seiner
  Spannung; ohne sie lässt ein Fit das Blockiermoment offen (docs/kalibrierung.md, „Der eigene Fit“).
  `alle` ist BAMs `all_record.py`: P 4, 8, 16 und 32, je `brutal`, `sin_sin`, `lift_and_drop`,
  `up_and_down`, `sin_time_square` – 20 Fahrten.
- **Ablauf je Fahrt** wie `bam/feetech/record.py`: eine Sekunde in der Startpose (Positionsmodus, P wie
  angegeben in den laufenden P, D 0), 6 s Bahn – je geschriebenem Ziel eine Lesung von Stellung,
  Geschwindigkeit, Spannung und Temperatur in einem Lesebefehl (record.py liest dreimal) –, zurück auf 0
  mit 1 rad/s, eine Sekunde dort, Drehmoment aus.
- **Das Protokoll** ist BAMs JSON, je Fahrt eine Datei `<Zeit>.json`. Geprüft: `bam.logs` liest es,
  `bam.process` rechnet es auf das feste Raster um. Danach `bam.fit` mit dem Feetech-Gesetz
  (`--actuator sts3215 --model m6`), wie der HLS1910-Fit in LuwuDynamics/xgoduck_rl entstanden ist.
- **Wozu:** prüfen, ob die eigenen HD-1910 zu diesem Fit passen (`params/1910_m6.json`), und sonst
  einen eigenen Fit machen. Ohne Servo: `--virtual` fährt dieselbe Messfahrt gegen den HD-1910-Simulator.
- Tests: `robot_bam_trajectories_are_bams` (die Bahnen gegen BAMs eigene Werte),
  `robot_bam_drive_writes_bams_log_on_the_virtual_servo`.

### Die Messfahrt beurteilen: ist das der Servo, für den trainiert wird?

Nach der letzten Fahrt hält `kern_robotd --messfahrt` die Protokolle selbst gegen das Servomodell, mit
dem Kern trainiert (Profil `hd1910`, BAMs Fit), und druckt das Urteil. Für Protokolle, die schon da
sind:

```
kern_robotd --messfahrt-pruefen messfahrten          # auf der Ente - gegen jeden Fit des Servos, mit dem nächsten
kern_lehrer --messfahrt-pruefen messfahrten          # auf jedem Rechner mit kern_lehrer (auch a.json,b.json)
```

- **Was geschieht:** Jede Fahrt wird auf Kerns Servo-Prüfstand nachgefahren (`lehrer::simulate_bam_drive`:
  derselbe Prüfstand und dasselbe Motormodell wie im Roboter) – mit dem Pendel des Protokolls (Masse,
  Länge, Armmasse wie `bam/testbench.py`), dem P der Fahrt, der Spannung, die der Servo selbst gemessen
  hat (Median; ohne Messwert das `vin` des Protokolls), ohne Bus-Verzögerung, ab der ersten gemessenen
  Stellung. Wo die Bahn das Drehmoment abschaltet (`lift_and_drop`), gibt der Motor nichts, auch keine
  Gegen-EMK; die Getriebereibung bleibt. Verglichen wird der simulierte Winkel mit dem gemessenen, zu
  jeder Lesung.
- **Versatz:** Der Arm hängt selten genau dort senkrecht, wo der Servo 0 liest (`--null`). Diese eine
  Zahl wird über alle Fahrten mitgeschätzt (±150 mrad) und ausgewiesen, wie BAM sein `q_offset` anpasst.
- **Ausgabe:** je Fahrt die mittlere absolute Abweichung (BAMs eigenes Maß), ihr quadratisches Mittel
  und die größte, in mrad; dann der Versatz, das Mittel über alle Lesungen und das Urteil:

  | Urteil | Mittel über alle Fahrten | Was folgt |
  |---|---|---|
  | `FITS` | bis 20 mrad | Der Servo ist der des Modells. Das Netz von mag ist für ihn trainiert. |
  | `BORDERLINE` | 20 bis 50 mrad | Nah am Modell, nicht dasselbe. Erst Masse, Länge und Akku der Messfahrt prüfen und ansehen, welche Fahrten weit weg sind; ein eigener Fit ist besser. |
  | `DIFFERS` | über 50 mrad | Ein anderer Servo als der des Modells: eigener Fit aus diesen Protokollen (`bam.fit --actuator sts3215 --model m6`), dann auf diesem Fit neu trainieren, bevor die Ente läuft. |

  `kern_lehrer --messfahrt-pruefen` und `kern_robotd --messfahrt-pruefen` enden mit 0 (`FITS`,
  `BORDERLINE`), 3 (`DIFFERS`) oder 1 (ein Protokoll ist nicht lesbar). Nach `--messfahrt` selbst bleibt
  der Code 0, wenn die Fahrt gelang.
- **Wie genau die Prüfung selbst ist:** Der Workflow Pollen-Referenz lässt die 20 Fahrten von
  `--trajektorie alle` von der Referenz fahren (`tools/referenz/messfahrt_soll.py`: der Fit in MuJoCo mit
  BAMs Regler, als BAM-Protokolle) und von Kern beurteilen. Gegen MuJoCo + BAM bleibt im Mittel 0,2 mrad
  (größte Abweichung einer Lesung 3,3 mrad, bei `lift_and_drop`), der Versatz 0. Gegen BAMs eigenen
  Simulator (`bam/simulate.py`, mit dem der Fit entstanden ist; er integriert die Reibung anders als
  MuJoCo) sind es im Mittel 8 mrad, fast alles beim frei schwingenden Arm von `lift_and_drop` (26 bis
  30 mrad je Fahrt, sonst 0,1 bis 6). Ein Servo, der dem Fit genau entspricht, kommt also mit höchstens
  etwa 8 mrad heraus – so viel der 20 mrad gehört der Prüfung, nicht dem Servo.
- **Die Schwellen** (20 und 50 mrad, `kBamFits`, `kBamBorderline` in `kern/lehrer/kalibrierung.h`) sind
  eine erste Setzung: An einem echten HD-1910 ist noch keine Messfahrt gefahren worden. Die erste echte
  Messfahrt zeigt, ob sie halten.
- Passt keiner der Fits, wird aus denselben Protokollen der eigene: `kern/tools/servo_fit.sh messfahrten
  <name>` (BAM, dann `kern_lehrer --servo-aus-fit`) schreibt das Servoprofil `kern/servos/<name>.json`;
  `--profil` nimmt bei `kern_lehrer` und `kern_robotd` einen Namen oder eine solche Datei
  (docs/kalibrierung.md, „Der eigene Fit“).
- Die Messfahrt stellt den Servo so, wie der Laufregler ihn stellt: Beschleunigung 0, Laufgeschwindigkeit
  frei (`ServoOps::release_speed`). BAMs `record.py` lässt beides, wie es ist; ein Fit soll aber den
  Servo beschreiben, wie der Roboter ihn fährt.
- Tests: `servo_drive_of_the_model_itself_fits_the_model`, `servo_drive_of_another_servo_does_not_fit`,
  `servo_drive_finds_the_benchs_zero`, `servo_drive_log_is_bams`.

## Zwilling: die echte Ente neben ihrer Simulation

`game::Twin` (`kern/game/twin.h`) stellt die echte Ente ihrer Simulation gegenüber, Takt für Takt, während sie läuft:

- **Die Figur** ist die echte Ente: dort hingestellt, wo ihre Messungen sie haben (Lage aus der IMU, Gelenke aus den
  Encodern). Wo sie im Raum ist, misst sie nicht; bis eine Kamera es sagt, ist sie dort, wo ihr Auflagepunkt war, plus
  wie er sich unter ihr bewegt hat (`GameWorld::walker_support`) – richtig, solange etwas von ihr auf dem Boden ruht,
  ohne zu rutschen.
- **Der Geist** ist die simulierte Ente, halb durchsichtig. Er bekommt dieselben Ziele wie die Servos der echten Ente
  (`set_walker_targets`) und wird zu Beginn jedes Fensters – 25 Takte, eine halbe Sekunde – in den Körper der echten
  gesetzt (`set_walker_body`). Was er bis zum nächsten Fenster anders macht, ist, was die Simulation falsch hat.
- **Die Differenz** hält der Zwilling je Gelenk und je Achse (Rollen, Nicken, Gieren des Geists gegen den echten
  Rumpf, Drehrate, Ort), nach der Zahl der Takte, die der Geist allein lief: Mittel (in welche Richtung die Simulation
  danebenliegt), quadratisches Mittel, Größtes (`Twin::differences`), dazu das letzte Fenster Takt für Takt.
- Ein verlorener Takt beginnt ein Fenster neu; über die Lücke wird nichts gemessen.

Gemessen an einer simulierten „echten“ Ente (Tests `micro_duck_twin_*`), HD-1910, 0,82 kg, laufend:

| echte Ente | Geist nach 25 Takten |
|---|---|
| genau das Modell (der Boden des Verfahrens) | Gelenke 6,3 mrad, Rollen 8,6 mrad, Nicken 20 mrad (Mittel +13 mrad) |
| Gewicht des Rumpfs 20 mm weiter hinten | Nicken im Mittel +0,33 rad |
| Gewicht des Rumpfs 20 mm weiter vorn | Nicken im Mittel −0,35 rad |

Ein verschobenes Gewicht zeigt sich also 25-fach über dem Boden, mit Vorzeichen. Der Boden selbst kommt daher, dass
die Geschwindigkeit des Rumpfs über dem Boden aus dem Auflagepunkt stammt und der Zustand der Servos nicht übernommen
wird. An der echten Ente ist nichts davon gemessen.

## Prüfen

```
CXX=g++ CC=gcc kern/tests/run.sh                 # die Unit-Tests oben
python3 kern/tests/robot_daemon_test.py          # der Daemon auf der virtuellen Ente: alles oben, auch Sturz, https/wss
python3 kern/tools/robot_vectors.py <replica>/software/studio > kern/tests/robot_vectors.inc
```
