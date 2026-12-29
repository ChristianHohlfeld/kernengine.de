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

Ein Positionsservo wie der Dynamixel XL330 wird so simuliert (`game::servo_step`, dieselbe Funktion
im Studio, im Lehrer und auf dem Prüfstand):

- Moment = clamp(K × (Ziel − Winkel), −T, T) − D × Geschwindigkeit
- dazu Coulomb-Reibung F im Gelenk
- die Trägheit des Rotors durch das Getriebe (Armature A) auf der Gelenkachse
- das Kommando kommt `delay` Sekunden nach dem Senden an

| Parameter | XL330 (Pollen) | Einheit |
|---|---|---|
| K Steifigkeit | 0,554 | N·m/rad |
| D Dämpfung | 0,053 | N·m·s/rad |
| F Reibung | 0,0048 | N·m |
| T Höchstmoment | 0,963 | N·m |
| A Armature | 0,0018 | kg·m² |
| Verzögerung | 20 (Training: 15–30) | ms |

Das Profil trägt auch, wie sicher die Werte sind (`spread*`, `delayMin/Max`). Das Training zieht
daraus je Episode für jeden Servo eigene Werte und für den Bus in jedem Physikschritt eine
Verzögerung (in ganzen Schritten, wie Pollens Training). So hängt das Netz
nicht an dem, was die Messung nicht festlegen konnte.

Profil als Datei (`kern_lehrer --beispiele DIR` schreibt `xl330.json`):

```json
{
  "kind": "servo",
  "name": "xl330",
  "stiffness": 0.554, "damping": 0.053, "friction": 0.0048, "torque": 0.963,
  "armature": 0.0018, "delay": 0.02,
  "spreadArmature": 0.1, "spreadFriction": 0.1, "delayMin": 0.015, "delayMax": 0.03
}
```

Ein anderer Servo ist ein anderes Profil. Ein Gerät, das sich grundsätzlich anders verhält (ein
Motor mit Momentenregelung, ein Linearaktor), bekommt ein eigenes Modell neben `servo_step`.

### Der zweite Servo: die Micro Duck mit Feetech HD-1910

Neben Pollens Ente mit XL330 kennt Kern die Micro Duck mit Feetech HD-1910-C001, wie sie die Replik
baut ([fanhao375/microduck-replica](https://github.com/fanhao375/microduck-replica)): Profil `hd1910`,
Motormodell `hd1910-m6` (`game::hd1910_profile`, `kern/src/game/servo.cpp`). Trainiert wird für sie
mit `kern_lehrer ... --profil hd1910`, auf mag mit `"servo": "hd1910"` im Dauerauftrag.

**Der Servo.** Die Zahlen sind ein gemessener BAM-Fit, nicht aus dem Datenblatt: `params/1910_m6.json`
aus [LuwuDynamics/xgoduck_rl](https://github.com/LuwuDynamics/xgoduck_rl) @ `a4c78aa` (Apache-2.0;
dort „HLS1910“), identifiziert auf BAMs Feetech-Gesetz (`bam/feetech/actuator.py`,
`STS3215Actuator`). Die Replik trainiert mit demselben Fit, und ihre Netze laufen auf echten
HD-1910-Enten. Das Gesetz unterscheidet sich vom XL330 an zwei Stellen: Das Tastverhältnis ist 0,166
je rad und P-Einheit mal dem gefitteten Faktor 1,3217, begrenzt auf 0,97; und die Firmware regelt auf
ein internes Ziel, das dem Kommando höchstens 100 rad/s folgt (dort so gesetzt, damit die Rampe der
Firmware nicht greift) und dort beginnt, wo der Servo steht. Firmware-P 5, D 0 – so stellt
`kern_robotd` die Servos vor dem Laufen ein.

| Parameter | HD-1910 (Fit) | XL330 (Pollen) |
|---|---|---|
| kt | 0,6238 N·m/A | 0,3660 N·m/A |
| R | 4,910 Ω | 2,811 Ω |
| Firmware-P | 5 | 200 |
| Steifigkeit bei 7,4 V | 1,03 N·m/rad | 0,554 N·m/rad |
| Haltemoment bei 7,4 V (Grenze des Tastverhältnisses) | 0,91 N·m | 0,963 N·m |
| Armature | 0,00178 kg·m² | 0,00181 kg·m² |

**Was das Training um ihn streut**, und woher:

| Größe | HD-1910-Ente | Quelle |
|---|---|---|
| Getriebereibung | Faktor 0,9–1,3, einer je Roboter | xgoduck_rl `SERVO_FRICTION_SCALE_RANGE` |
| Rotorträgheit | ±10 % je Servo | xgoduck_rl `ARMATURE_RANDOMIZATION_RANGE` (wie Pollen) |
| Getriebespiel | ±1,5° (statt ±1°) | xgoduck_rl `robot_walk_backlash.xml` |
| Bus-Verzögerung | 0–6 Physikschritte (0–30 ms), in jedem Schritt neu | xgoduck_rl `delay_min_lag`, `delay_max_lag`; Pollens 3–6 liegen darin |
| Akku | 6,5–8,2 V, Einbruch 0–0,2 V je N·m, nie unter 6 V | der Akku der Micro Duck (Pollens `vin_range`), nicht der des XgoDuck (7,4–8,0 V): Die Replik hat Pollens Akku, und der Daemon zeigt ihn von 6,6 V (leer) bis 8,2 V (voll) |
| Gewicht des Roboters | 782–820 g, je Roboter gezogen, bis die gebaute Ente gewogen ist | unten |

Alles andere am Roboter (Massen- und Schwerpunktstreuung, Sohlen, Stöße, Sensoren) ist Pollens Rezept.

**Das Gewicht.** Pollens Modell wiegt 737 g und ist mit dem XL330 gebaut (18 g). Ein HD-1910 wiegt
21 g (±2, Datenblatt): Mit 15 Servos wiegt die Ente mindestens 45 g mehr, also 782 g. Die Erbauer
der Replik trainieren auf einem Modell von 820 g (auch die geänderten Druckteile; nicht gewogen).
Solange die eigene Ente nicht gewogen ist, zieht das Training das Gewicht je Roboter zwischen beiden.
Der Unterschied zum Modell sitzt dort, wo die Servos sitzen: Jeder Körper trägt ihn nach der Zahl
seiner Servos (Rumpf 2, Hüftteil 1, Oberschenkel 2, Unterschenkel 1, Hals 2, Kopfgelenk 1, Kopf 2),
Masse und Trägheit gleichermaßen. **Die gebaute Ente wiegen** (mit Akku, Küchenwaage) und das Gewicht
eintragen: `kern_lehrer ... --masse 0.812` oder `"robotMass": 0.812` im Dauerauftrag
(gewogen wird im Roboter-Panel, docs/eigene-ente.md, Schritt 6; den Dauerauftrag ändert `kern/tools/ente-gewicht.sh 812`) – dann wird nichts mehr gezogen, und
mag trainiert vom Stand des laufenden Trainings weiter (docs/lehrer-mag.md, „Weiter statt von null“).

**Berechnet, bis die Waage es sagt (11.12.2026): 820 g.** Stückgewichte nennt keine der Stücklisten
(Replik `BOM/README.md`: 33 Druckteile, 23 Kaufteile, ohne Massen; Pollens README nur „about 800 g“
für das Original). Gerechnet ist deshalb aus dem, was Massen hat:

| Teil | g | Woher |
|---|---|---|
| Rumpf mit Akku (NP-F550), Radxa, Platinen, 2 Servos | 199,2 | Pollens Modell (Massen aus dem CAD, XL330) |
| Bein links: Hüfte 23,0 + 6,2, Oberschenkel 48,2, Unterschenkel 21,6, Knöchel und Fuß 30,0 | 129,0 | Pollens Modell |
| Bein rechts, dasselbe | 129,0 | Pollens Modell |
| Hals 36,8 + 5,7 | 42,5 | Pollens Modell |
| Kopf 48,6 + 188,8 | 237,4 | Pollens Modell |
| **Pollens Modell** | **737,2** | |
| 15 Servos HD-1910 statt XL330, je 21 statt 18 g | +45,0 | Datenblätter |
| **Untergrenze** | **782,2** | |
| HD-1910-Fassung der Replik: andere Teile am Servohorn, 2 Verstärkungsplatten am Oberschenkel, Metallteile, ToF-Modul | +37,8 | Modell der Erbauer der Replik: 820 g gesamt |
| **Eingetragen** | **820** | |

Die Gegenprobe von oben: Pollens gebautes Original wiegt „about 800 g“, 63 g mehr als sein Modell
(Kabel, Schrauben, was ein CAD nicht wiegt); mit den 45 g der Servos wären es 845 g. 820 g liegt
zwischen Untergrenze und dieser Obergrenze, 6 g über ihrer Mitte, und ist die einzige Zahl, die für
genau diese Bauform gerechnet wurde. Unsicher bleibt es um etwa ±30 g. Das Training zieht mit festem
Gewicht weiter die Rumpfmasse je Roboter (Pollens Rezept), die Ente ist also nicht auf das Gramm
trainiert. Eingetragen mit `kern/tools/ente-gewicht.sh 820 --berechnet`.

**Gewogen (Chris, 29.12.2026, Küchenwaage mit 1 g Teilung).** Das gilt seitdem für die gebaute Ente (`game::built_duck_profile`,
`kern/servos/hd1910-chris.json`):

| | gewogen | Modell (Pollens CAD mit HD-1910) |
|---|---|---|
| ganze Ente mit Akku | 782 g | 782,2 g |
| Kopf mit Bügel, am Kopfgelenk (`head_pitch`) getrennt | 232 g | 252,1 g |
| Rest mit Hals und Akku (Akku 97 g, 2S 18650) | 547 g | 530,2 g |
| Schwerpunkt des Kopfstücks vor der Schnabelachse | 4 mm (von Hand balanciert) | 10 mm |

Der Hals blieb am Rumpf und zählt mit den 42,8 g des CAD zum Kopf: `robotHead` 0,275 und `robotHeadForward`
−0,005925: Mit diesen Massen liegt der Schwerpunkt des Kopfstücks dann 4,0 mm vor der Schnabelachse (mit −0,005 waren es 5,1 mm;
ChatGPT hat es nachgerechnet, der Test `the_built_duck_weighs_what_the_scale_said` hält es auf 0,1 mm). Nicht gemessen sind die Höhe des Schwerpunkts, seine Lage links und rechts und die
Verteilung im Rest; dort gilt das CAD. Test `the_built_duck_weighs_what_the_scale_said`.

**Wie sicher ist das Servomodell?** Geprüft ist, dass Kern das Modell richtig rechnet: am
Servo-Prüfstand gegen MuJoCo mit BAM (`tools/referenz/hd1910_soll.py` im Workflow Pollen-Referenz,
docs/referenzvergleich.md Teil 3). Nicht geprüft ist, wie gut der Fit die eigenen Servos trifft. Es
gibt einen zweiten, offiziellen Fit von Feetech (`ftservo/ftservo-bam` auf Gitee,
`feetech_hd1910_7_4V/m6.json`, mit einem eigenen HD1910-Gesetz: 0,163 je rad und P). Er weicht ab –
laut der Replik (docs/HD-1910-M6参数来源.md): Haltemoment 1,37 statt 0,91 N·m (das Datenblatt nennt
15 kg·cm = 1,47 N·m bei 7,4 V), Steifigkeit bei P 5 1,15 statt 1,03 N·m/rad, andere lastabhängige
Reibung. Im Bereich kleiner Regelfehler, in dem die Ente läuft, liegen beide nah beieinander; an der
Sättigung ist der hier verwendete Fit schwächer als das Datenblatt. Welcher die eigenen Servos besser
trifft, zeigt nur eine Messung: `kern_robotd --messfahrt` an einem Servo mit Pendelarm
(docs/roboter.md, „Messfahrt“). Den Vergleich mit dem Modell macht die Messfahrt am Ende selbst, und
`kern_lehrer --messfahrt-pruefen <Ordner>` (oder `kern_robotd --messfahrt-pruefen`) für vorhandene
Protokolle: Jede Fahrt wird mit dem Modell nachgefahren, die mittlere Abweichung des Winkels über alle
Fahrten ist das Urteil – bis 20 mrad ist es der Servo des Modells (`FITS`), bis 50 mrad grenzwertig,
darüber ein anderer Servo, der einen eigenen Fit und ein neues Training braucht (docs/roboter.md, „Die
Messfahrt beurteilen“). Geprüft ist die Prüfung selbst gegen die Referenz: dieselben 20 Fahrten in
MuJoCo mit BAM kommen mit 0,2 mrad heraus, in BAMs eigenem Simulator mit 8 mrad. Die Schwellen sind an
echten Servos noch nicht geeicht.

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
- CMA-ES passt K, D, F, T, A und die Verzögerung an, bis die simulierten Winkel die gemessenen
  treffen (kleinster quadratischer Fehler). Gestartet wird beim Profil `--profil` (sonst XL330).
- Ausgabe: Fehler vorher und nachher, auf den Anpassungs-Logs **und** auf den Prüf-Logs. Nur der
  Prüf-Fehler sagt, ob das Modell den Servo erklärt oder nur die Kurven auswendig kann.

Test `lehrer_calibrates_a_servo_from_bench_logs`: ein Servo, der vom Nennprofil abweicht (K −20 %,
D +30 %, F +50 %, T −10 %, A +20 %, 30 ms Verzögerung). Zwei Logs werden angepasst, ein drittes mit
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
kern_lehrer --task velocity --profil hd1910 --out velocity.onnx   # ein Servo, den Kern beim Namen kennt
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

## Zwei Fits desselben Servos: `hd1910` und `hd1910-b`

Chris' beide Servo-Sätze sind derselbe Servo, der **Feetech HD-1910-C001** („9 kg" und „12 kg" in den
Shop-Titeln sind dessen Blockiermoment bei 4,8 V bzw. 6 V, nicht zwei Bauarten). Für ihn liegen in
LuwuDynamics/xgoduck_rl (a4c78aa) zwei BAM-Fits, beide an fremden Exemplaren gemessen:

| Profil | Datei | Blockiermoment bei 7,4 V · 0,97 | wer trainiert damit |
|---|---|---|---|
| `hd1910` | `xgoduck/params/1910_m6.json` | 0,912 N·m | XgoDuck; mags Dauerauftrag |
| `hd1910-b` | `xgoduck/params/roulade/1910_m6.json` | 1,094 N·m | niemand (liegt daneben) |

Ein dritter, von Feetech selbst (1,37 N·m), ist bekannt, seine Datei aber nicht abrufbar; das Datenblatt
nennt 1,47 N·m. Welcher zu den eigenen Servos passt, sagt nur die Messfahrt: `kern_robotd --messfahrt-pruefen`
hält die Fahrten gegen jeden Fit desselben Servos und nennt den nächsten („nearest: …"); `--profil hd1910-b`
beurteilt gegen den zweiten.

Dass die Wahl zählt, ist gemessen (13.12.2026, Netz `velocity-ede63ecc-19500`, auf `hd1910` trainiert,
`kern_lehrer --eval n.onnx --task velocity --profil … --masse 0.82`): auf `hd1910` steht es, läuft
0,240 m/s, dreht 0,791 rad/s und fällt in 0 von 32 variierten Episoden; auf `hd1910-b` läuft es 0,218 m/s,
dreht 0,792 rad/s und fällt in 4 von 32. Trainieren auf dem zweiten Fit: `"servo": "hd1910-b"` im
Dauerauftrag (der Dienst auf mag kennt die Namen des Trainers, `lehrer_remote.py` `SERVOS`).

## Der eigene Fit

Passt keiner der beiden Fits zu den eigenen Servos, entsteht aus den Messfahrten ein eigener – mit
demselben Werkzeug, mit dem die beiden entstanden sind (Rhoban BAM, `bam.fit --actuator sts3215 --model m6`):

```
kern_robotd --messfahrt --id 1 --masse 0.2 --laenge 0.1 --armmasse 0.01 --logs messfahrten --trajektorie alle
kern/tools/servo_fit.sh messfahrten hd1910-chris        # schreibt kern/servos/hd1910-chris.json
```

Dann `"servo": "hd1910-chris"` in `kern/tools/mag-auftrag.json`, die Profildatei mit eingecheckt. Das Profil
gehört zum Auftrag (sein Hash steht im Schlüssel des Auftrags, `mag-lehrer-update.sh` `note`): Ein neu
vermessener Servo unter demselben Namen ist ein neuer Auftrag; sein Training setzt auf dem bisherigen auf.

**Was das Skript tut** (`kern/tools/servo_fit.sh`, jeder Schritt mit dem Werkzeug, das ihn festlegt):

1. BAM beim festgenagelten Stand (`tools/referenz/quelle.json`, auch die Pakete: `pakete_fit`) rechnet die
   Fahrten auf 5 ms um (`bam.process`) und sucht die Parameter (CMA-ES, 100000 Versuche – BAMs Vorgabe).
   Die Sollwert-Rampe der Firmware wird nicht angepasst, sondern auf „keine“ gesetzt (`max_velocity`
   100 rad/s) – wie in XgoDucks Fit-Dateien (dort steht genau 100,0) und wie die Messfahrt fährt (sie gibt
   die Laufgeschwindigkeit des Servos frei). Mit angepasst, findet die Suche nicht hin: 0,22 rad nach
   20000 Versuchen (CI-Lauf vom 13.12.2026), gegen 0,03 rad nach 2500 mit gesetzter Rampe.
   Die Fahrten eines P (8; `--validierung`) hält BAM zurück (`--validation_kp`): Der Fit sieht sie nie.
2. `kern_lehrer --servo-aus-fit fit.json --name <name>` macht daraus das Servoprofil: den Motor aus dem Fit
   (`register_servo_fit`, `kern/src/game/servo.cpp`) im selben Aufbau wie `hd1910` (`hd1910_duck`: dieselben
   Gelenke, Grenzen, P). Was BAM nicht anpasst, bleibt das des HD-1910: 7,4 V, die Firmware-Konstanten der
   STS-Familie, die Totzeit des Befehls (`command_delay`; BAMs Datei hat keine, XgoDucks Dateien haben eine).
3. `kern_lehrer --messfahrt-pruefen` hält die Fahrten gegen das neue Profil: erst die, aus denen der Fit
   entstand, dann die zurückgehaltenen. Erst `FITS` auf den zurückgehaltenen beendet das Skript mit Erfolg.

**Was bewiesen ist.** Aus XgoDucks Fit-Datei gemacht, ist das Profil Bit für Bit der eingebaute `hd1910`:
Motor, Profil, 40 variierte Regelschritte, und es übersteht den Weg durch die Datei
(`servo_of_ones_own_fit_is_the_servo_kern_trains_on`). Ein Netz trägt den Servo, auf dem es trainiert
wurde, mit (`servo`, `servo_device` in seinen Metadaten); `kern_robotd` sagt beim Start, ob es für die
Servos der Ente trainiert wurde, und warnt sonst.

**Was `FITS` nicht beweist.** Ein Fit trifft die Fahrten, aus denen er entstand, auch mit falschen
Parametern: Nach 4000 Versuchen an 16 Fahrten des zweiten Fits (13.12.2026, von BAMs Simulator gefahren)
lagen BAMs Wert bei 14,8 mrad und Kerns Urteil bei 14,1 mrad (`FITS`) – das Blockiermoment aber bei
1,66 statt 1,09 N·m. Mit den wahren Parametern sind es 3,5 mrad. Darum die zurückgehaltenen Fahrten und
BAMs volle 100000 Versuche als Vorgabe; und darum misst der Job `servo-fit` (Pollen-Referenz, von Hand
gestartet, er rechnet Stunden) an Fahrten eines bekannten Servos, wie nah der ganze Weg dem wahren Servo kommt.

**Das Blockiermoment braucht die Fahrt `brutal`.** Der erste Lauf dieses Jobs (13.12.2026, 20000
Versuche, die vier Bahnen von BAMs heutigem `trajectory.py`, Fahrten des `hd1910`) fand Steifigkeit,
Dämpfung, Reibung und Trägheit genau (1,031 / 0,0796 / 0,0158 / 0,00178 gegen 1,031 / 0,0795 / 0,0158 /
0,00178), traf alle Fahrten auf 0,25 mrad (BAM) – und nannte ein Blockiermoment von 1,884 statt
0,912 N·m. Kerns Urteil auf den zurückgehaltenen Fahrten: `FITS`, 8,5 mrad. Der Grund ist das Modell
selbst: Unterhalb der Spannungsgrenze wirken nur `kt·gain/R` (Steifigkeit) und `kt²/R` (Dämpfung);
`kt`, `R` und `error_gain_ratio` lassen sich gemeinsam verschieben, ohne dass sich eine Fahrt ändert –
nur die Grenze `0,97·V·kt/R` wandert. Und die vier Bahnen erreichen sie kaum: größtes Tastverhältnis
0,5 bei `sin_sin`, `lift_and_drop`, `up_and_down`; `sin_time_square` ist in 1 bis 6 von 100 Lesungen
an der Grenze. BAM hatte dafür eine fünfte Bahn, `brutal` (eine Vierteldrehung auf einen Schlag;
eingeführt zusammen mit der PWM-Grenze 0,97 des STS3215, `0639780`), später aus `trajectory.py`
genommen. Die Messfahrt fährt sie wieder (`--trajektorie alle`: 20 Fahrten). Mit ihr, gleiche Zeit,
gleicher Servo (lokal, je etwa 7900 Versuche): Blockiermoment 0,914 statt 0,912 N·m; ohne sie 1,224.
Der Job prüft seither, dass Blockiermoment, Steifigkeit und Dämpfung des gefundenen Servos auf ein
Zehntel die des wahren sind.

**Der Beleg mit `brutal`** (13.12.2026, derselbe Job, 20000 Versuche, 15 Fahrten angepasst, die 5 von
P 8 zurückgehalten): BAM trifft die Fahrten auf 0,005 mrad, und der gefundene Servo ist der wahre –
Blockiermoment 0,912 N·m, Steifigkeit 1,031, Dämpfung 0,0796, Reibung 0,0158, Trägheit 0,00178 gegen
0,912 / 1,031 / 0,0795 / 0,0158 / 0,00178. Kerns Urteil auf den zurückgehaltenen Fahrten: `FITS`,
7,7 mrad – die Grundabweichung der Prüfung gegen BAMs Simulator, dieselbe wie mit dem eingebauten
`hd1910` selbst. 20000 Versuche (etwa 50 Minuten auf einem Kern) reichen an diesen störungsfreien
Fahrten; für echte, verrauschte bleibt BAMs Vorgabe von 100000.

Was das für die beiden vorhandenen Fits heißt: Ob XgoDucks Messfahrten `brutal` enthielten, ist nicht
bekannt. Ihre Blockiermomente (0,912 und 1,094 N·m) bei fast gleicher Steifigkeit (1,031 und 1,024)
sind das Bild eines Fits ohne sie. Welches Blockiermoment die eigenen Servos haben, sagt die eigene
Messfahrt: An den `brutal`-Fahrten liegen die beiden Fits 14 bis 55 mrad auseinander (P 8 bis 4), an
den übrigen kaum.
