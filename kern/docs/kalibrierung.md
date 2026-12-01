# Kalibrierung: der digitale Zwilling

Ein Netz, das im Lehrer lernt, soll auf dem echten Micro Duck laufen. Dafür muss die Simulation den
echten Roboter treffen. Kern erreicht das, ohne Box3D anzufassen: Box3D rechnet die starren Körper,
Gelenke und Kontakte. Was ein echtes Gerät darüber hinaus tut (ein Servo mit seinem Regler, seiner
Reibung, seiner Latenz), ist ein kleines **Gerätemodell** mit Parametern in echten Einheiten, dem
**Profil**. Profile werden an Messungen des echten Geräts angepasst und an anderen Messungen geprüft.

| Teil | Wo | Was |
|---|---|---|
| Gerätemodell Servo | `include/kern/game/servo.h`, `src/game/servo.cpp` | Gesetz des Positionsservos, Profil als JSON |
| Profil XL330 | `game::xl330_profile()` | Pollens Werte (BAM-Modell „m6“ bei 7,4 V) |
| Prüfstand | `src/lehrer/kalibrierung.cpp` | ein Servo mit bekannter Last in Box3D, Anpassung mit CMA-ES |
| Abgleich | `compare_robot_log` | ein Log des ganzen Roboters gegen die Simulation |
| Werkzeug | `kern_lehrer --kalibrieren / --abgleich / --profil` | |

## 1. Das Servomodell

Studio, Lehrer, Spiel und Prüfstand benutzen den gleichen zustandsbehafteten Motorpfad.
Die aktuelle Profilversion ist bam-motor-v6; ältere Profile werden abgewiesen.
`kern_lehrer --beispiele DIR` erzeugt das vollständige neue Profil. Die elektrische
Parametrisierung ist bei bekannten Referenzwerten für Spannung und Motorkonstante äquivalent
zu den nominalen Größen K, D und T. Der Prüfstand optimiert diese drei Größen, den passiven
Reibungsfaktor und die Totzeit gegen Winkelmessungen. Die reflektierte Rotorträgheit wird nicht
optimiert, weil Stock-Box3D den generalisierten Term nicht implementiert.
Unabhängige Identifikation von Widerstand, Motorkonstante, Versorgung und Reglerparametern
erfordert zusätzliche Messkanäle (Strom, Spannung, PWM). Eine kleine Winkelfehler-RMS ist
keine Hardwarefreigabe. Siehe microduck-actuator-reference.md und robot-hardware-release.md.

## 2. Prüfstand: ein Servo, gemessen und angepasst

### Messprotokoll

1. **Aufbau:** Servo fest eingespannt, Achse waagerecht. Ein Arm mit Gewicht daran.
   - Masse von Arm und Gewicht wiegen (0,1 g genau).
   - Abstand des Schwerpunkts zur Achse messen (Arm auf einer Kante ausbalancieren).
   - Trägheit um den eigenen Schwerpunkt aus der Form rechnen (bei kleinen Gewichten klein gegen
     m·r²).
   - Winkel 0 = Arm hängt senkrecht nach unten.
2. **Servo wie im Roboter betreiben:** gleiche Firmware-Einstellungen (Positionsmodus, P/I/D-Gains,
   Profil), gleiche Spannung (7,4 V), Return Delay Time 0, gleicher Bus-Takt.
3. **Signale** (je Last), mit mindestens 100 Hz Positions-Abfrage:
   - Sprünge zwischen mehreren Winkeln (klein und groß, z. B. ±0,2 und ±0,9 rad)
   - ein Chirp 0,5 → 4 Hz, Amplitude 0,5 rad
   - ein Rechteck ±0,3 rad
4. **Zwei oder drei Lasten** (z. B. 50 g an 5 cm, 120 g an 6 cm). Mindestens ein Log je Servo wird
   **nicht** zur Anpassung benutzt (Prüf-Log).
5. **Mehrere Servos messen.** Die Streuung zwischen den Exemplaren wird zum `spread` im Profil.

### Log-Format (CSV)

```
# mass 0.05
# arm 0.05
# inertia 1e-05
# horizontal 1
time,target,angle
0,-0.5,0
0.005,-0.5,-0.0123
...
```

`time` in Sekunden, `target` = gesendeter Zielwinkel (zum Sendezeitpunkt), `angle` = gemessener
Winkel, beides in Radiant.

### Anpassen und prüfen

```
kern_lehrer --kalibrieren steps.csv,chirp.csv --pruefen rechteck.csv --out xl330_unit3.json
```

- Der Prüfstand baut den Servo mit seiner Last in Box3D, in derselben Skalierung und mit derselben
  Gelenkweichheit wie die Ente, und spielt die gesendeten Ziele ab.
- CMA-ES passt K, D, F, T und die Verzögerung an, bis die simulierten Winkel die gemessenen
  treffen (kleinster quadratischer Fehler). Gestartet wird beim Profil `--profil` (sonst XL330).
- Ausgabe: Fehler vorher und nachher, auf den Anpassungs-Logs **und** auf den Prüf-Logs. Nur der
  Prüf-Fehler sagt, ob das Modell den Servo erklärt oder nur die Kurven auswendig kann.

Test `lehrer_calibrates_a_servo_from_bench_logs`: ein Servo, der vom Nennprofil abweicht (K −20 %,
D +30 %, F +50 %, T −10 %, 30 ms Verzögerung). Zwei Logs werden angepasst, ein drittes mit
anderem Signal und anderer Last geprüft. Der Prüf-Fehler sinkt dabei auf unter ein Fünftel und unter
3 mrad.

## 3. Abgleich: der ganze Roboter

Der Roboter zeichnet je Regeltakt (50 Hz) auf, was sein Netz gesehen hat (61 Werte) und was es
gesendet hat (14 Aktionen). Er steht zu Beginn still in Grundstellung.

```
kern_lehrer --abgleich roboter.csv --profil xl330_unit3.json
```

- Die Simulation startet stehend und bekommt Takt für Takt die Aktionen aus dem Log.
- Verglichen wird, was die Sensoren melden: Gyro, Schwerkraftvektor, Gelenkwinkel und
  -geschwindigkeiten (RMS, und je Gelenk).
- Das ist der verbleibende Abstand zur echten Welt. Er wird mit jedem besseren Profil kleiner.
  Bleibt ein Gelenk auffällig, fehlt dort etwas im Modell (z. B. Getriebespiel).

Test `lehrer_replays_robot_logs_against_the_simulation`: Ein Log aus der Simulation, abgespielt mit
denselben Servos, ergibt Abstand **0** (Bit für Bit, docs/lehrer.md, Determinismus). Mit anderen
Servos ergibt es einen messbaren Abstand.

Die Simulation ist deterministisch auf jeder Plattform. Ein Unterschied zum echten Log ist deshalb
ein echter Modellfehler und kein Rauschen der Simulation.

## 4. Training mit dem kalibrierten Profil

```
kern_lehrer --task jump --profil xl330_unit3.json --out jump.onnx
```

Die Enten im Training bekommen die Servos des Profils, mit seinen Streuungen.

## 5. Grenzen und nächste Schritte

- **Noch keine echten Messdaten.** Alles oben ist mit Logs aus der Simulation geprüft. Sobald ein
  Prüfstand misst, gilt dasselbe Werkzeug für echte Logs.
- **Getriebespiel** ist nicht im Modell. Pollens MJCF hat eine Variante mit Spiel
  (`robot_*_backlash.xml`). Der Abgleich zeigt, ob es fehlt; dann bekommt `servo_step` einen
  Spielbereich.
- **Bekannte Lücke:** `kick_right` kippt in Kern nach dem Tritt um (docs/walker.md, Abschnitt 12).
  Kandidaten: Spiel, Kontaktweichheit, Fußreibung. Das ist ein Fall für den Abgleich mit einem
  Roboter-Log.
- **IMU:** Rauschen und Latenz stehen in der Variation des Trainings (`Task::Noise`). Ein eigenes
  IMU-Profil folgt, wenn ein Log zeigt, dass es nötig ist.
- **Skalierung:** Die 4-fache Ente ist der echte Roboter in anderen Einheiten
  (docs/physics.md, Abschnitt 1).

## Elektrische Messdaten

Zusätzlich zu den bisherigen drei CSV-Spalten akzeptiert der Prüfstand genau acht synchronisierte SI-Spalten: time,target,angle,speed,pwm,voltage,motor_current,bus_current. PWM ist vorzeichenbehaftet [-1,1], motor_current der tatsächlich gemessene Wicklungsstrom, nicht der Batteriestrom. bus_current ist der gemessene Gesamtstrom der Versorgung. Optionaler Kommentar `# open_circuit_voltage 8.0` ist die gemessene Leerlaufspannung dieses Versuchs, nicht ein Schätzwert. Der lineare Ausgleich von U_pwm = R I + ke omega identifiziert R und ke nur bei unabhängiger Anregung; BAM setzt kt=ke in reflektierten SI-Einheiten voraus. Ein unabhängiger Drehmomentsensor ist für die Bestätigung von kt erforderlich. Der Ausgleich V_oc - V_bus = R_bus I_bus verwendet nur Entladedaten. Die Winkeloptimierung hält identifizierte elektrische Parameter fest. Fehlende oder singuläre Messungen werden nicht als erfolgreiche elektrische Identifikation ausgegeben. Ein reines Winkelprofil bleibt eine Vorschaukalibrierung; niemals Hardwarefreigabe.

## Physischer Getriebeprüfstand

`kern_lehrer --kalibrieren fit1.csv,fit2.csv --pruefen hold.csv --pruefstand rig1.json,rig2.json --pruefstand-pruefen hold.json --aktor Output --gelenk 0 --profil start.json --out result.json`

Jede Messreihe hat ihre eigene physische Level-Datei mit tatsächlich gemessener Last, Gehäuse, Rotor, Wellen, Lagern und Zahnkontakten. Der Prüfstand startet dieselbe headless GameWorld wie der Lehrer, nutzt dieselbe Motorinstanz, denselben Spannungsbus und dieselben Box3D-Schritte wie Studio und Spiel. Die Winkel stammen aus dem nativen Abtriebsgelenk. Kein Nachstellen der Startlage; Anfangswinkel und Abtastzeit müssen mit dem Modell übereinstimmen. Fehlschläge sind kein Nullfehler, sondern machen den Fit ungültig. Die einfache Pendelversion bleibt ausschließlich für die nicht zertifizierte direkte Vorschau und synthetische Tests. Im elektrischen CSV einer physischen Übersetzung bedeutet speed die auf den Abtrieb bezogene gemessene Rotorwinkelgeschwindigkeit (omega_rotor/N), nicht die möglicherweise abweichende Abtriebsdrehzahl. Die resultierenden elektrischen Koeffizienten sind ebenfalls abtriebsbezogen. Alle realen Lastdaten gehören in das Modell, nicht in eine zusätzlich aufaddierte Ersatzmasse.


## Numerischer Konvergenztest des gesamten Roboters

```sh
kern_lehrer --konvergenz roboter.csv --robot-level measured.json --out convergence.json
```

Die exakt gleiche offene Aktionsfolge wird auf drei unabhängigen Welten mit 16, 32 und 64 nativen Solver-Slices pro festem 100-Hz-Weltschritt wiedergegeben. Der 50-Hz-Regeltakt, die physische Geometrie, die Masse, das Motorprofil, die Firmware-Zeiten und der Startzustand bleiben gleich; kein Training und keine Parameteranpassung. Die 32/64-Slice-Varianten sind numerische Diagnosewerte, keine Änderung am gespeicherten 16-Slice-Referenzmodell. Der Vergleich enthält RMS- und Maximalfehler von Rumpfposition, Quaternion-Winkel, Gelenkwinkel und tatsächlicher Gelenkgeschwindigkeit in realen SI-Einheiten, Einzelgelenkmaxima sowie die Anzahl der Abtastzeitpunkte mit unterschiedlichen Kontaktflags. Er umfasst Start und Endzustand; ungültige oder nicht endliche Logs werden zurückgewiesen. Ohne `--robot-level` gilt das Ergebnis nur für die nicht zertifizierte direkte XL330-Vorschau. Der Rückgabewert 0 bedeutet ausschließlich, dass die Diagnose berechnet wurde. Ob die Abweichungen für eine bestimmte Anwendung hinreichend klein sind, ist gegen vorher festgelegte Anforderungen zu bewerten; Kontaktwechsel können die punktweise Konvergenz begrenzen. Ein Konvergenzreport ist weder ein bestandener Bewegungstest noch ein Hardwarezertifikat. Die Hardwarefreigabesperre bleibt erhalten.
