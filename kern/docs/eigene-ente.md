# Die eigene Ente: bauen, einrichten, trainieren, laufen

Der ganze Weg für eine Micro Duck mit **Feetech HD-1910-C001** (die Replik,
[fanhao375/microduck-replica](https://github.com/fanhao375/microduck-replica)), von den Teilen bis zum
Laufen auf einem selbst trainierten Netz. Jeder Schritt nennt, wo die Einzelheiten stehen.

| Schritt | Womit | Fertig, wenn |
|---|---|---|
| 1. Teile | Replik-CAD (HD-1910-Version), 15 Servos, Radxa Zero 3W, IMU-Platine, Akku | alles da |
| 2. Servos nummerieren | Kern Studio → Roboter → „Neue Servos (IDs)“ | 15 IDs vergeben |
| 3. Zusammenbauen | Anleitung der Replik | steht |
| 4. Kern auf die Ente | ein Befehl auf der Radxa | Panel verbindet |
| 5. Einrichten | Panel: Richtung, Nullpunkte, IMU | Start-Checkliste grün |
| 6. Wiegen | Küchenwaage | Gewicht im Dauerauftrag |
| 7. Servo nachmessen (empfohlen) | `kern_robotd --messfahrt` | Protokolle da |
| 8. Trainieren | mag, von selbst | Netz besteht die Prüfung |
| 9. Netz auf die Ente | Panel oder Datei | Daemon meldet das Netz |
| 10. Laufen | Panel, Gamepad | läuft |

## 1. Teile

- Druckteile und Stückliste: [fanhao375/microduck-replica-cad](https://github.com/fanhao375/microduck-replica-cad),
  **HD-1910-Version** (die Teile am Servohorn sind andere als beim XL330 und nicht mischbar).
- 15 × Feetech **HD-1910-C001**. „9 kg“ und „12 kg“ sind derselbe Servo bei 4,8 V und 6 V; das
  Datenblatt nennt 15 kg·cm bei 7,4 V.
- Elektronik wie beim Original: Radxa Zero 3W, IMU-Platine am Servo-Bus (ID 200), Akku mit zwei Zellen.

## 2. Servos nummerieren – vor dem Einbau

Jeder Servo kommt mit ID 1. Einzeln an den Bus hängen und im Panel unter „Neue Servos (IDs)“ die ID
seines Platzes geben: rechtes Bein 10–14, linkes Bein 20–24, Hals, Kopf, Schnabel 30–34
(docs/roboter.md, „Das Panel“). Eingebaut geht das nicht mehr einzeln.

## 3. Zusammenbauen

Nach der Anleitung der Replik (PDF und Videos im CAD-Repository).

## 4. Kern auf die Ente

Auf der Radxa, als root:

```
curl -fsSL https://kernengine.de/robot/install.sh | sudo bash -s -- --replace
```

Dann im Browser `https://kernengine.de/editor/` → Roboter → Adresse `<ente>.local` → „Der Ente
vertrauen“ (docs/roboter.md, „Auf der Ente“).

## 5. Einrichten

Im Panel, in dieser Reihenfolge (docs/roboter.md, „Das Panel“):

1. **Scannen**: 15 Servos und die IMU-Platine antworten.
2. **Richtung** je Gelenk prüfen (±20 Schritte; die Tabelle zeigt Modell-Grad).
3. **Nullpunkt-Kalibrierung**: Ente gerade aufgestellt (Beine gestreckt, Füße flach, Kopf geradeaus).
4. **IMU-Einbaulage**: die fünf Schritte.
5. Die Start-Checkliste in der Übersicht zeigt, was noch fehlt. Der Regler bleibt gesperrt, bis die
   Kalibrierdatei `motion_enabled = true` und `imu_mount_verified = true` sagt.

## 6. Wiegen

Die fertige Ente **mit Akku** auf die Küchenwaage. Das Gewicht in kg kommt in den Dauerauftrag
(`kern/tools/mag-auftrag.json`):

```
"servo": "hd1910",
"robotMass": 0.812
```

Ohne diese Zeile trainiert mag mit einem Gewicht zwischen 782 g und 820 g, je Roboter gezogen
(docs/kalibrierung.md, „Das Gewicht“). Mit ihr trainiert es genau für die eigene Ente. Eine Änderung am
Dauerauftrag startet das Training auf mag von selbst neu.

## 7. Servo nachmessen (empfohlen)

Das Servomodell ist ein Fit aus dem XgoDuck-Projekt. Ob die eigenen Servos dazu passen, zeigt eine
Messfahrt an **einem** Servo mit Pendelarm und bekanntem Gewicht (docs/roboter.md, „Messfahrt“):

```
systemctl stop kern-robotd
kern_robotd --messfahrt --id 1 --masse 0.2 --laenge 0.1 --logs messfahrten --trajektorie alle
```

Die Protokolle sind BAMs Format. Passt das Modell nicht, entsteht aus ihnen mit BAM ein eigener Fit
(`bam.fit --actuator sts3215 --model m6`). Was dazu bekannt ist – auch der zweite, offizielle Fit von
Feetech – steht in docs/kalibrierung.md, „Wie sicher ist das Servomodell?“.

## 8. Trainieren

mag trainiert den Dauerauftrag von selbst (docs/lehrer-mag.md): Laufen nach Pollens Rezept, für die
HD-1910-Ente. Alle 500 Runden legt es das Netz als Zweig `netz/velocity-<Lauf>-<Runde>` ab (eine Datei
`n.onnx`). Geprüft wird ein Netz so, auf dem Roboter, für den es trainiert ist:

```
kern_lehrer --eval n.onnx --task velocity --profil hd1910 [--masse 0.812]
```

Bestanden hat es, wenn es steht, vorwärts läuft und dreht, 20 s ohne Sturz, auch gestreut (32
Episoden mit Gewicht, Akku, Reibung, Verzögerung, Stößen wie im Training).

## 9. Netz auf die Ente

- Im Panel: unter „Lehrer“ ein Netz des Levels „Als Laufnetz“ senden.
- Oder als Datei: `n.onnx` nach `/opt/kern-robot/policies/velstand.onnx` auf der Ente kopieren, dann
  `systemctl restart kern-robotd`.

Beim Start meldet der Daemon im Protokoll, für welche Servos das Netz trainiert ist. Ein Netz von
Kerns Lehrer läuft auf der Ente so, wie es trainiert wurde (docs/roboter.md, „Laufen“). Ein Netz für
XL330-Servos auf dieser Ente meldet er als Warnung.

## 10. Laufen

Erst gehalten oder aufgehängt, mit der Hand am Not-Aus („Alle loslassen“). Dann auf dem Boden: Panel
„Laufen (Kern-Regler)“ oder Gamepad. Das Roboter-Log (je Takt 61 Beobachtungen und 14 Aktionen) zeigt
danach, wie weit Ente und Simulation auseinanderliegen (`kern_lehrer --abgleich`, docs/kalibrierung.md).

## Was offen ist, solange die Hardware fehlt

- **Gewicht**: bis zum Wiegen ein Bereich (Schritt 6).
- **Servomodell**: richtig gerechnet (geprüft gegen MuJoCo mit BAM), aber an den eigenen Servos noch
  nicht gemessen (Schritt 7).
- **Auf echter Hardware** ist dieser Weg noch nicht gegangen worden. Daemon, Bus und Panel sind gegen
  die aufgezeichneten Bytes der Replik und auf der virtuellen Ente geprüft (docs/roboter.md).
