# Für KI-Agenten: wo wir stehen, was wir machen

Diese Datei liest jeder Agent zuerst, der an diesem Repository arbeitet. Wer einen Schritt fertig
macht, schreibt sie im selben Pull Request fort: was jetzt steht, was läuft, was als Nächstes kommt.
Stand: 31.12.2026.

Auf `main` laufen zwei Arbeitsstränge, die sich `main`, die CI und die Regeln teilen:

- **Die Ente** (Training, Servo, Roboter): die Abschnitte bis „Als Nächstes“.
- **Blueprints und SpawnCity** (Editor, C++-Teilmenge, Tempo): der Abschnitt „Strang Blueprints und SpawnCity“ weiter unten.

Wer an einem Strang arbeitet, schreibt dessen Abschnitt fort.

## CI ab 29.12.2026

Vor dem Merge müssen CI und Pollen-Referenz grün sein. Für den Trainingsstart auf einem festen
Commit gelten dieselben Prüfungen für genau diesen Stand. Der mag-Auftrag muss die Startsperre
auch auf dem Server bestehen. Der echte Trainer und sein WASM-Modul werden getrennt vom Studio gebaut.
Die nativen Tests laufen vollständig in vier Prozessen, die Pollen-Prüfungen teilen sich einen Trainer.
Die automatische Veröffentlichung einschließlich Update-Test, Kennungsvarianten, Skala, Konverter,
Roboterdienst, Firmware, Murmel und Browser folgt im separaten CI-Nachlauf nach der grünen CI auf
main. SpawnCity folgt dort ebenfalls der CI und prüft Änderungen am Spiel weiterhin im eigenen PR.
Der Vergleich „Blueprints als C++ gegen den Interpreter“ (20 der 32 Minuten der nativen Tests) folgt ebenfalls dort;
vor dem Merge läuft er nur, wenn ein PR anfasst, woraus die Klassen entstehen (`blueprints-nativ.yml`).
Nur Artefakte des auslösenden Builds übernehmen. Rote Nachläufe beheben, vor der Veröffentlichung
müssen die zugehörigen Prüfungen grün sein.

Im Studio-Test der eingestellten Ente (`kern/tests/e2e/studio_e2e.mjs`) ist der Sollwert des
Kopfversatzes −5,9 mm. Für den Auftrag in Metern prüft der Test exakt `-5.9 / 1000`.
Das JavaScript-Literal `-0.0059` liegt einen darstellbaren Wert daneben (Nachlauf von #258).

## Das Ziel (Ente)

Chris' echte Micro Duck (Pollen Robotics' Entwurf, nachgebaut mit Feetech-HD-1910-Servos, 0,82 kg)
soll laufen und aufstehen, und sie soll weiter trainiert werden können. Kern ist der ganze Stack dafür:
Engine (C++20, Box3D), Simulation der Ente, Trainer (`kern_lehrer`), Roboter-Daemon (`kern_robotd`).
Trainiert wird genau nach Pollens Rezepten (`pollen-robotics/microduck_rl`, mjlab), 1:1.

## Arbeitsweise

- **Nicht raten.** Jede Zahl und jede Ursache kommt aus Pollens Quellen (festgenagelt in
  `tools/referenz/quelle.json`) oder aus einer Messung. Eine Vermutung ist keine Erklärung.
- **Sauber, nicht hacky.** Fertig heißt im Stack integriert, getestet, dokumentiert, CI grün.
- **Jeden Teilschritt einzeln mergen**, sobald er fertig ist. Ein Thema je Commit.
- **Rechenzeit nicht verbrennen.** Jedes Training hat ein Ende, das sich prüfen lässt. Das Ende kommt
  aus dem, was die Quelle ausliefert, nicht aus dem Maximum der Konfiguration. Ein Training, das
  festsitzt, wird abgebrochen und die Ursache gesucht.
- Tests werden nie aufgeweicht. Zahlen werden ehrlich berichtet, Ungeprüftes wird so genannt.

## Feste Regeln

- Box3D wird nur über `kern/third_party/box3d/kern-armature.patch` geändert.
- **Ein laufendes Training auf mag wird nicht angefasst** (Chris, 27.12.2026: „Is inakzeptabel so“, zwei Läufe gingen an einem
  Morgen verloren). Bis das Laufen für `hd1910-chris` zu Ende ist: `kern/servos/hd1910-chris.json` und seine
  Stufe in `mag-auftrag.json` nicht ändern. Jedes Release wartet von selbst, bis ein Lauf fertig ist (`kern/docs/lehrer-mag.md`, „Während der Auftrag trainiert“).
- Kein Force-Push, nie direkt auf `main`. Gemergt wird nur bei grüner CI (Workflows CI und
  Pollen-Referenz). SpawnCity läuft nachgelagert auf `main` (Chris, 25.12.2026) und vor dem Merge nur bei Änderungen am
  Spiel selbst; ist es auf `main` rot, wird das Spiel nicht veröffentlicht und der Fehler dort behoben.
- Firmware und die Web-Dateien des Spiels SpawnCity werden nicht angefasst; neu konvertierte
  Artefakte kommen aus dem CI-Workflow `spawncity-konvert.yml`.
- Das Repository ist öffentlich: nichts über Netzwerk, Nutzer oder Schlüssel.

## Wie die Ente lernt (Überblick)

- Rezepte in `kern/src/lehrer/`: `velocity` (Laufen), `standup` (Aufstehen), `velstand` (das eine Netz:
  läuft, steht, fällt geschützt, steht auf; lernt durch Destillation vom Läufer und vom Aufsteher).
  Beschreibung: `kern/docs/lehrer.md`.
- Kollisionen der Ente je Rezept wie in Pollens Modell (`game::DuckCollisions`: `walking`, `standup`,
  `all`; `scene` ist Kerns ganze Ente für Studio und Roboter). `tools/referenz/kollisionen.py` prüft
  jedes Rezept Teil für Teil in der CI (`kern/docs/walker.md`).
- Belohnungen gegen Pollens Simulator und Formeln: `tools/referenz/aufstehen_soll.py`,
  `velstand_soll.py`, `belohnung_soll.py` (`kern/docs/referenzvergleich.md`).
- Trainiert wird auf dem Server mag (GPU). Der Dauerauftrag ist `kern/tools/mag-auftrag.json`, eine
  Folge von Stufen. mag holt jede veröffentlichte Version von `main` selbst, baut den Trainer und
  startet die Stufe. Was mag tut, steht alle zehn Minuten auf dem Zweig `mag/bericht`; geprüfte Netze
  liegen auf `netz/<aufgabe>-<lauf>-<runde>`, bestandene auf `netz/<aufgabe>-<servo>-bestanden`
  (`kern/docs/lehrer-mag.md`).
- Bestanden heißt: `kern_lehrer --eval` sagt `verdict: PASS`. Laufen: steht still, mindestens die
  halbe verlangte Geschwindigkeit (0,3 m/s) und Drehrate (0,8 rad/s), höchstens eine von 16 gestreuten
  Episoden mit Sturz. Aufstehen: aus Bauch-, Rücken-, Sitz-, Seiten- und Standlage und in neun von zehn
  gestreuten Episoden. velstand: beides.

## Stand

| Netz | Stand |
|---|---|
| Laufen, HD-1910 | **bestanden** (Lauf `ede63ecc`). Runde 19 500 ist in `kern_robotd` eingebaut (`kern/policies/velocity_hd1910.onnx`): 0,24 m/s bei 0,3, 0,79 rad/s bei 0,8, 0 von 32 Stürzen. |
| Aufstehen, HD-1910 | **bestanden** (Lauf `c921d396`, beendet 17.12.2026 nach 3 bestandenen Prüfungen in Folge ab Runde 4000; jede Prüfung von Runde 25 bis 5000 bestanden). Runde 5000 (`kern/policies/standup_hd1910.onnx`) ist das Netz des Roboters `hd1910` (Kopf des Modells): oben aus dem Bauch nach 0,3 s, Rücken 0,5 s, Sitz 0,2 s, Seite 0,4 s, 64 von 64 gestreuten Episoden; 40 Würfe unter dem Regler des Daemons 40 von 40. Der Lauf begann als Pollens `alpha_stand` (`startFrom`); von null (Lauf `d19e217c`) fand das Rezept den Weg aus dem Liegen nicht – gemessen: die Streuung fiel bis Runde 300 auf 0,11, bevor die Starts aus dem Liegen kommen (`kern/docs/lehrer.md`, „Aufstehen: von null und vom Vorbild“). Die Stufe steht unverändert im Dauerauftrag (beendet; sie zu ändern würde sie neu starten). |
| Aufstehen, geratener Kopf 380 g | nicht mehr eingebaut (29.12.2026); **bestanden** (Lauf `2e3a6e38`, beendet 28.12.2026 nach den Prüfungen 4000, 4500, 5000: je 64 von 64). Runde 5000 ist `kern/policies/standup_hd1910_heavy.onnx`: kein Schlag des Kopfes in 64 Episoden, der ganze Regler des Daemons mit 295, 360 und 400 g und bis 2 Takte Verspätung 96 von 96 (Runde 500: 95). Als Aufsteh-Lehrer von velstand besteht es nicht (46 von 64). |
| Laufen, `hd1910-chris` | im Dauerauftrag, von null neu seit 29.12.2026 abends: Pollens Rezept, die Befehle 0–30 statt 15–30 ms zu spät (unten), höchstens 50 000 Runden, Ende nach 3 bestandenen Prüfungen in Folge ab Runde 2000. Der Lauf davor, `9369f92d`, ist auf Chris' Wort beendet (Prüfungen: 1500 und 2000 bestanden, 2500 und 3000 nicht: Rechtsbogen). Auf der gewogenen Ente besteht der eingebaute Läufer `velocity_hd1910`: 0,21 m/s bei 0,3, 0,81 rad/s bei 0,8, 2 von 96 Stürzen; der Aufsteher `standup_hd1910` 64 von 64. `velstand_hd1910` besteht dort nicht (0,14 m/s, verlangt 0,15). Der Lauf `5939d1b2` ist beendet (31.12.2026, 07:59, Endstand Runde 8521): Die Prüfungen 7500, 8000 und 8500 bestanden in Folge. Davor: 2000 nicht (3 von 32 Stürzen), 2500 und 3000 bestanden, 3500 nicht (0,055 m/s nach vorn: Die Ente selbst geht 0,19 m/s, im Rechtsbogen), 4000 und 4500 bestanden, 5000 nicht (Linksbogen), 5500 bestanden, 6000 nicht (0,116 m/s, Linksbogen), 6500 bestanden, 7000 nicht (3 Stürze). **Runde 8000 ist der Läufer der gebauten Ente (nächste Zeile; Chris, 31.12.2026: auf seiner Ente läuft das Netz, das auf ihr trainiert ist).** Gemessen ist es nicht das bessere: Über 168 gleiche Läufe mit der Streuung des Trainings (54 davon geradeaus) hat das beste, Runde 8000, 159,6 Belohnung und dreht geradeaus im Mittel des Betrags 0,060 rad/s, der eingebaute Läufer `velocity_hd1910` 161,2 und 0,045 (im Paar: Belohnung −1,6 ± 0,5, Drall +0,015 ± 0,015; mit einer zweiten Saat −1,4 ± 0,4 und +0,003 ± 0,013). Die anderen bestandenen, Belohnung / Drall: 2500 154,0 / 0,087; 3000 154,8 / 0,100; 4500 157,1 / 0,071; 5500 157,8 / 0,085; 6500 157,6 / 0,055; 7500 158,6 / 0,062; 8500 159,3 / 0,057. Die gewogene Ente ohne Streuung steht mit Runde 8000 nach 20 s 0,49 m rechts (eingebaut 0,32 m links), dreht bei wechselnden 0–30 ms Verspätung 0,057 rad/s (eingebaut 0,008) und geht erst ab 0,2 m/s (eingebaut ab 0,15). Die Ursache des Dralls ist nicht gefunden; die Belohnung bleibt Pollens (Chris, 30.12.2026). Belohnung und Drall wurden bis zuletzt besser: Der Stand des Lerners ist gesichert (auf mag; die Netze auf `netz/velocity-5939d1b2-<Runde>`), ein Weitertrainieren wäre eine neue Stufe. Verglichen werden Netze so, über Bauart und Verspätung gestreut, nicht am Versatz eines einzigen sauberen Laufs: Der hängt an einer festen Verspätung (Runde 2500: 0,051 rad/s bei 5 ms, 0,008 bei wechselnden 0–30 ms). Das Werkzeug dafür liegt noch nicht im Repository („Als Nächstes“, Schritt 10). |
| Läufer der gebauten Ente | **eingebaut (31.12.2026):** `kern/policies/velocity_hd1910-chris.onnx`, Runde 8000 des Laufs `5939d1b2` (beendet 31.12.2026 nach den bestandenen Prüfungen 7500, 8000, 8500; Pollens Rezept von null auf der gewogenen Ente). `kern_robotd` trägt es als `alpha_walking.onnx`, die gebaute Ente im Studio und im Spiel läuft darauf (`kRobotNetworks`, `hd1910-heavy`); `velocity_hd1910.onnx` bleibt das Netz des Roboters `hd1910`. Chris' Entscheidung: Auf seiner Ente läuft das Netz, das auf ihr trainiert ist, und es ist der Lauf-Lehrer ihres velstand (nicht „das zuletzt bestandene auf mag“, das wäre Runde 8500). Gemessen ist es nicht das bessere: über 168 gleiche Läufe mit der Streuung des Trainings 159,6 Belohnung und 0,060 rad/s Drall geradeaus gegen 161,2 und 0,045 von `velocity_hd1910.onnx`; ohne Streuung nach 20 s 0,49 m rechts gegen 0,32 m links, geht ab 0,2 statt 0,15 m/s. Unter dem Regler des Daemons mit `standup_hd1910.onnx`: 40 Würfe, 40 von 40 auf, läuft 0,216–0,222 m/s, 40 von 40 wieder auf (`the_built_duck_gets_up_stands_and_walks`). An echter Hardware ungeprüft. |
| Aufstehen, `hd1910-chris` | zweite Stufe des Dauerauftrags, von null nach Pollens Rezept, höchstens 15 000 Runden, Ende nach 3 bestandenen Prüfungen in Folge ab Runde 4000. Runde 2500 ist der gemeinsame Entscheidungspunkt von Claude und ChatGPT (Notiz der Stufe). `alpha_stand` als Startnetz wäre eine Abweichung und braucht Chris' Zustimmung. Auf `main` kommt die Stufe erst, wenn das Laufen durch seine Prüfungen beendet, seine Sicherung geprüft und der Start freigegeben ist (von Chris, oder von ChatGPT und Claude gemeinsam): Steht sie auf `main`, gibt mag sie, sobald kein Training läuft oder wartet – auch nach einem bloßen Anhalten des Laufens (`order` in `kern/tools/mag-lehrer-update.sh`). |
| velstand, HD-1910 | **bestanden** (Lauf `d8e78f8d`, beendet 18.12.2026 nach den Prüfungen 2950, 3000, 3500; vom Lerner des Laufs `56b2f8ad` weiter, Aufsteh-Lehrer Pollens `alpha_stand`). Runde 3500 ist eingebaut (`kern/policies/velstand_hd1910.onnx`), seit 27.12.2026 nicht mehr die Voreinstellung (unten): steht, 0,219 m/s bei 0,3, 1,43 rad/s bei 0,8, 0 von 32 Stürzen, aus allen Lagen auf, 64 von 64; unter dem Regler des Daemons 40 Würfe 40 von 40, läuft 0,217–0,219 m/s (`kern/docs/walker.md`, „velstand für die HD-1910“). Der Lauf `56b2f8ad` davor hatte den HD-1910-Aufsteher als Lehrer, der aufsteht, solange er die Gelenke sieht, aber nicht so, wie velstand ihn die Ente zeigt (ab 75° ohne Gelenke): aus der Rückenlage 10 von 28 (`kern_lehrer --eval … --task velstand --als-lehrer`); ein eigener Aufsteher wird Lehrer erst, wenn er auch so besteht (`als-lehrer.txt`). |

**Gewicht und Schwerpunkt im Editor** (28.12.2026; Chris: „individuell die Gewichte anpassen … Center of Mass visuell
… simpel“): Details › Weight and centre of mass hat Regler für Gewicht, Kopf und dessen Schwerpunkt der ausgewählten Ente.
Die Werte gehen über `set_duck_build` auf die Körper, nach demselben Gesetz wie im Training (`kern/docs/walker.md`). Der
Viewport zeigt den Schwerpunkt mit Lot. Details › Walker › Brain wählt je Rolle der Gangart ein anderes Netz, das Kern
trägt. Voreingestellt ist das des Roboters, also das bestandene, das auch auf der echten Ente läuft. „Train a fresh network
for this duck on mag“ stellt den Lehrer auf diese Ente, so wie sie eingestellt ist (mag: `robotHeadForward`,
`robotHeadUp`, `headPlace`).

**Gewogen statt geraten** (29.12.2026): Chris hat die Ente am Kopfgelenk getrennt. Der Kopf mit Bügel wiegt 232 g, der Rest
mit Akku 547 g; der Kopf balanciert 4 mm vor der Schnabelachse (`kern/docs/kalibrierung.md`, „Gewogen“). Vom 27.12. an
hatten Profil und Training einen geratenen Kopf von 380 g ± 45 g, bis 0,04 s Verspätung und einen Median des Kreisels. Das hatte
niemand gemessen, und auch der bestandene Läufer fiel darauf in 25 von 32 Episoden. Alles, was unten zum „schweren Kopf“
steht, gilt für diese geratene Ente. **Regel: In `built_duck_profile` und `hd1910-chris.json` kommt nur, was gewogen, gemessen
oder aus dem CAD ist**; der Test `the_built_duck_weighs_what_the_scale_said` hält die Wägung fest.

**Nur Pollens Training, mit den gewogenen Werten** (Chris, 29.12.2026, für den Lauf unten freigegeben): keine Vergleichsläufe,
keine Varianten. Es gibt drei Trainings nach Pollens Rezepten: Laufen, Aufstehen, velstand. Jede Abweichung braucht Chris'
Freigabe und steht dann als `"abweichung"` mit Grund in der Stufe. Drei Prüfungen halten das:

- `kern/tools/pollen_pruefen.py`, in der CI und auf mag vor jedem Start: Auftrag und Profil (von null, Pollens Rundenzahl,
  4096 Enten, die gewogenen Massen, keine Streuung, Verspätung oder Filter über Pollen hinaus). Sonst startet mag nichts.
- `tools/referenz/rezept_soll.py` (Workflow Pollen-Referenz; Laufen und seit 29.12.2026 Aufstehen): Befehle, Lehrpläne, Streuungen, Rauschen, Gewichte der
  Belohnungen und PPO, Zahl für Zahl gegen Pollens eigene Konfiguration (deren Dateien laufen dafür).
- `tools/referenz/kollisionen.py`: Im Lauftraining kollidiert genau, was bei Pollen kollidiert. Bis 29.12.2026 hatte Kern 63
  Hüllen mehr. Der Schwerpunkt jedes Kopfteils wird einzeln gestreut wie bei Pollen, vorher nur der des Kopfstücks.

ChatGPT hat die Strategie und den Quelltext gegengelesen (29.12.2026). Angeglichen sind seitdem auch: die Normierung nach jedem
Schritt über alle Enten wie in rsl_rl (`Ppo::collect_in_step`; der Test `lehrer_learns_as_rsl_rl_does` hält zwei Runden gegen
rsl_rl 5.0.1 selbst, `tools/referenz/ppo_soll.py`); genau 4096 Enten bei jeder Zahl von Threads; der Kritiker mit den
Gelenkgeschwindigkeiten von jetzt; Gyro und Schwerkraft je mit eigener Verspätung; was eine Ente ist (Rumpfmasse, Sohlen,
Encoder, IMU-Einbau, Akku) einmal je Ente statt je Episode; Lehrpläne (Kern war eine Runde zu früh);
Getriebereibung ×0,9–1,1; der Schwerpunkt des Kopfs (−5,925 mm). Die Prüfung „steht still“ sieht jetzt auch Drehen und
Weggehen zur Seite, und mag prüft je Runde eine Datei, die sich nicht mehr ändert (`kern/tools/mag_netz.py`).

Was anders bleibt: die Servos (HD-1910 statt XL330), ihre Befehlsverspätung (0–30 ms, 0 bis 6 Physikschritte, wie xgoduck_rl sie für
diesen Servo trainiert; Pollens 15–30 sind die des XL330 – Chris, 29.12.2026: Mit 15–30 lag die geprüfte Ente, 6 ms nach dem Fit,
außerhalb dessen, was das Training zog, `kern/docs/lehrer.md`; der ganze Weg am Bus der echten Ente ist nicht gemessen) und der Simulator (Box3D statt MuJoCo). Im Browser sammeln die Worker eine
ganze Runde mit festen Normierern. Offen, vor dem jeweiligen Schritt: Der Daemon filtert den Gyro mit einem Median, den das
Training nicht hat (vor der echten Ente); `teachers()` nimmt für `hd1910-chris` einen Aufsteher auch ohne bestandene
Lehrerprüfung (vor velstand); warum das Aufstehen von null in Kern nicht lernt (vor standup).
Die Läufe A bis D (`3d6b8f77`, `fb25cae1`, `0c4defd7`, `7d6f4237`) lernten auf der geratenen Ente und sind wertlos; D ist am
29.12.2026 gestoppt. Der Lauf danach, `9369f92d`, ebenso, am Abend; seine Netze sind verworfen. Der jetzige läuft bis zu seinem Ende: Solange er läuft, bleiben `kern/servos/hd1910-chris.json` und
seine Stufe in `kern/tools/mag-auftrag.json`, wie sie sind; Veröffentlichungen warten auf mag von selbst.

**Ein fester Commit auf mag, ohne Veröffentlichung:** Mit einer SHA als Argument vergleicht `mag-lehrer-update.sh` die Kennung des
Trainers nicht mit der CI. Darum den Commit auschecken und Commit und Kennung (Schritt „The trainer's id“ im Job `build`) in eine
Datei `{"sha": …, "trainer": …}` schreiben, die `KERN_STUDIO_BUILD_URL=file://…` dem Aufruf `--auto` nennt: Rechnet der Build auf mag
anders, startet nichts. Ausgeführt in der Umgebung des Update-Dienstes (dessen Checkout sieht nur er).

**Eine Ente, überall** (27.12.2026; Chris: „Ich will konsistentes Verhalten sowohl für die echte Ente als auch die simulierte,
auch in den Beispiellevels und überall“): Die Ente des Beispiel-Levels, die aus dem Content Drawer und die unter `kern_robotd`
sind die gebaute (`game::kBuiltDuck`, `hd1910-heavy`: gewogen 0,782 kg, Kopf 275 g wie `kern/servos/hd1910-chris.json`), auf denselben
Netzdateien, in der Gangart alpha: `velocity_hd1910-chris.onnx` läuft (seit 31.12.2026, vorher `velocity_hd1910.onnx`), `standup_hd1910.onnx` (Lauf `c921d396`, Runde 5000,
bestanden) steht und steht auf; `velstand_hd1910.onnx` ist wählbar. Vorher war jede simulierte Ente Pollens XL330 mit Pollens Netzen, und
der Daemon fuhr velstand. **Ein besseres bestandenes Netz einsetzen:** Datei nach
`kern/policies` (Zeile in dessen README), dann `kRobotNetworks` (`kern/src/game/walker_policy.cpp`), `KERN_POLICIES`
(`kern/web/studio/game.mjs`) und `kern/tools/kern_robotd_networks.S`; `tools/microduck_netze.py --check` sagt, was davon fehlt.
Gemessen in der Simulation: 40 von 40 Würfen auf, 0,246 m/s bei 0,3 (`kern/docs/walker.md`); an der echten Ente nicht.
Die Pause beim Hochheben ist auf `auto` unter alpha an, solange das Stand-Netz die Ente hat, unter velstand immer.
Im Studio und im Spiel wählt Details › Robot (`components.controller.servos`: `hd1910-heavy`, `hd1910`, `xl330` Pollens) Servos,
Gewicht, Gangart und Netze auf einmal (`game::set_duck_robot`). Ein Level ohne Angabe ist mit Pollens Ente gemacht und behält sie.
Der Lehrer trainiert Bewegungen eines Levels auf ihr und führt sie auf ihr vor (`recipe_for`; probiert 27.12.2026: „bow“, 114
Runden, Episoden 76 von 80 Takten lang, wie auf Pollens Ente); auf mag ist sie vorgewählt (`hd1910-chris`). Pollens Rezepte ohne
`--profil` bleiben auf seinem Roboter. Die Spielschicht `play.onnx` (Ball, Socke) hat auf Pollens Ente
gelernt und ist im Beispiel-Level aus: Die gebaute fiel darunter 26-mal in 40 Minuten, ohne sie nie (28.12.2026; Version 1179
hatte sie noch an). Offen: sie auf der gebauten Ente trainieren (`spielen.cpp`), am besten auf dem neuen Läufer.

## Als Nächstes

1. Erledigt (17.12.2026): Kerns Aufsteher für die HD-1910 ist in `kern_robotd`, Studio und Spiel eingebaut.
2. mags Updater (17.12.2026): Eine durch ihre Prüfungen beendete Stufe ist erledigt, auch für einen neuen
   Trainer (`passed` in `kern/tools/mag-lehrer-update.sh`); `netz/<Aufgabe>-<Servo>-bestanden` wechselt bei
   einem Lauf mit `endAfterPasses` erst ab `endNotBefore`. Vorher gab ein Release mit neuem Trainer die beendete
   Aufsteh-Stufe neu, brach velstand ab und überschrieb das bestandene Netz mit Runde 25 (von Hand behoben; das
   bestandene Netz ist wieder `c921d396` Runde 5000).
3. Erledigt (18.12.2026): velstand für die HD-1910 hat bestanden und ist Voreinstellung in `kern_robotd`, im
   Studio und im Spiel das velstand des Roboters `hd1910`. Beide Stufen des Dauerauftrags sind beendet; mag
   trainiert nichts, bis eine neue Stufe kommt.
4. Ein Nachtraining mit dem eigenen Servomodell (nach der Messfahrt, Schritt 6) ist die nächste Stufe für mag.
   Ebenso, wenn die gebaute Ente über 0,9 kg wiegt: das eingebaute velstand besteht mags Prüfung von 0,75 bis
   0,90 kg, bei 1,00 kg nicht (gemessen 19.12.2026, `kern/docs/walker.md`). Vor dem Bau geprüft (19.12.2026): der
   veröffentlichte arm64-Daemon trägt alle drei Netze; gefüttert wie `kern_robotd` gibt der Regler mit ihnen
   dieselben Ziele wie in der Simulation (beide Gangarten); „Erster Start“ nennt vor den Nullpunkten die Richtungen.
   Der Daemon misst das Tempo seines Reglers (`tick_hz`, `tick_ms`, Panel „Laufen“, Warnung im Protokoll), und
   seine Welt rechnet keine Physik mehr (`set_controllers_only`): 6,4 → 0,5 ms je Takt auf der virtuellen Ente,
   dieselben Ziele. Auf der Radxa gemessen ist es nicht – das zeigt das Panel beim ersten Stehen.
5. Offen, ohne Eile: ob Pollens eigenes Aufsteh-Training von null seine Streuung ebenso schnell verliert
   (die Kurve ist nicht veröffentlicht) oder Kern dort abweicht.
6. An der Hardware (Chris): der erste Start, geführt im Roboter-Panel („Erster Start“, `kern/docs/roboter.md`):
   installieren, verbinden, Nullpunkte, IMU, Not-Aus, stehen, laufen, wiegen (eingestellt 0,82 kg). Danach die
   Messfahrt mit einem Servo (`kern/docs/kalibrierung.md`); daraus das eigene Servomodell und ein Nachtraining.
   Stand der gebauten Ente (23.12.2026, von Chris' Bot gemeldet, nicht selbst gemessen): Sie fällt nach dem
   Aufstehen auf den Hinterkopf. Auf ihr liefen dabei ein fremd geänderter Daemon (Optionen, die es hier nicht
   gibt) und fremde Netze, und der Akku (2S ohne BMS) hatte 5,2–5,5 V in Ruhe, 4,6 V unter Last – das Servomodell
   rechnet mit 7,4 V und nie unter 6,0 V. Vor jedem weiteren Versuch: Akku geladen, der veröffentlichte Daemon
   (`install.sh --replace`), dann die Pose „Null“ ansehen. In der Simulation gemessen (782 g, gefüttert wie
   `kern_robotd`): Mehr Gewicht im Kopf (120 g vom Rumpf) lässt die Ente nach vorn fallen; nach hinten fällt sie
   bei einem Schwerpunkt 25 mm weiter hinten oder bei 8° Nullpunktfehler an Knie oder Knöchel, 4° hält sie aus.
   Die Posen des Panels gehen seit dem 23.12.2026 durch die Kalibrierdatei wie die Ziele des Reglers
   (`ServoOps::official_goals`): Vorher rechneten sie mit festem 2048, und bei einer Datei mit anderen
   Nullpunkten (auf Chris' Ente bis 225 Schritte, 20°) meinten Pose und Regler verschiedene Haltungen.
   Der Daemon schützt den Akku (23.12.2026): Unter 6,6 V in Ruhe nimmt der Regler die Ente nicht, eine Sekunde
   unter 6,0 V beim Laufen beendet es (`kBatteryEmptyV`, `kBatteryFloorV` in `kern/tools/robotd_system.h`;
   `robot_daemon_test.py` prüft es an der virtuellen Ente, `virtual_volts`). Vorher warnte er nur.
   Ein Daemon hat die Ente (24.12.2026; Chris: „es war möglich, auf der Ente zweimal zu starten, und nie klar, wie
   man sie startet“): `kern_robotd` sperrt seinen Zustandsordner und den Servo-Bus (Sperren des Kernels, sie enden
   mit dem Prozess); ein zweiter Start endet mit Exit 3 und sagt, wer die Ente hat; der Installer beendet von Hand
   gestartete Daemons. Geprüft an der virtuellen Ente und an einem Pseudo-Terminal als Bus (`robot_daemon_test.py`),
   an der echten Ente nicht. Gestartet wird nichts von Hand: der Dienst `kern-robotd` (`kern/docs/roboter.md`).
   Zugang zur Ente (24.12.2026; Chris: „zu komplex zu verbinden, fehleranfällig“ – „zuverlässig, sicher, easy“):
   Der Installer gibt einen Link aus, die Ente selbst (ihr eigenes Kern Studio; die Seite verbindet sich von
   allein). Standard ist Tailscale, wenn es auf dem Board läuft (Tailscale Serve, wie bei mag: gültiges Zertifikat,
   nur die Geräte des Tailnets, kein Schlüssel); im eigenen Netzwerk verlangt die Ente ihren Schlüssel, den der
   Link hinter `#key=` trägt – vorher durfte jeder im Netzwerk die Servos fahren, WLAN setzen und ssh-Schlüssel
   eintragen. Ein Befehl auf der Ente: `kern-duck` (Links und Stand, restart, log, update, access, key). Geprüft mit
   einem nachgestellten Tailscale und im Browser an der virtuellen Ente; an der echten Ente und mit einem echten
   Tailnet nicht (`kern/docs/roboter.md`, „Zugang“). Gesichert wird aus dem Panel (24.12.2026; Chris: „Ich brauche
   keine Befehle für die Ente … ein nahtloses System im Frontend“): Der Installer macht keinen Schlüssel mehr –
   sonst hätte ein Update aus dem Panel (das alte Daemons ohne Argumente starten) das Studio ausgesperrt, das es
   ausgelöst hat. Die Ente ist nach der Installation im Netzwerk offen, das Panel sagt es und sichert sie mit einem
   Druck (`op: "secure"`: die Ente macht ihren Schlüssel, das Gerät behält ihn und gibt den Link weiter). Tailscale richtet
   das Panel ein (ein Knopf unter Verbindung; die Anmeldung bei Tailscale ist ein Link, den das Panel zeigt) –
   geprüft gegen ein nachgestelltes Tailscale, das auf seine Anmeldung wartet, nicht gegen ein echtes. Offen im
   Frontend: die Messfahrt, die erste Installation auf einem leeren Board (braucht ein fertiges Image).
   Die Karte im Roboter-Panel (24.12.2026; Chris: „nie klar, wie man sie startet“): ganz oben der Zustand der Ente in
   einem Satz und drei Knöpfe – Start (steht auf und steht bereit), Stopp, Alle loslassen. `robot_panel_e2e.mjs` prüft
   es an der virtuellen Ente (Start, Stopp, Loslassen, Start danach, Deutsch). Das Panel zeigt zuerst, was man mit
   einer eingerichteten Ente braucht (acht Abschnitte); Einrichten und Werkzeuge (14 Abschnitte) warten hinter einem
   Knopf, und ein Schritt des ersten Starts öffnet, was er braucht.
   Der Gesamtablauf am Telefon (24.12.2026, Chris: „Prüf den gesamten flow auf reibungslosen Ablauf“), gemessen an
   der virtuellen Ente mit dem Link des Installers (390×780): Das Panel kam als zugeklappte Zeile von 44 px am
   unteren Rand, Karte und Start waren nicht zu sehen, und im Viewport stand die Stadt von Orb Run. Jetzt kommt das
   Panel über den Link der Ente aufgeklappt, und die Seite der Ente zeigt das Level „Micro Duck“ (ein eigenes Level
   der letzten Sitzung bleibt). „Bewegung freigegeben“ (vorher „Für die Laufzeit freigegeben“) ist ein Knopf des
   ersten Starts, sobald Nullpunkte und IMU fertig sind; vorher änderte man dafür die Kalibrierdatei von Hand.
   Laufen ohne einen Abschnitt zu öffnen: Die Karte bleibt beim Scrollen oben stehen (Stopp immer erreichbar) und
   trägt, solange der Regler die Ente hat, einen Stick (ziehen: laufen und drehen; loslassen: stehen; Befehl `pad`
   mit dem Loslassen des Daemons nach 0,5 s). Vorher lagen die Schieber dafür im zugeklappten Abschnitt „Laufen“.
   Das Studio der Ente ist das veröffentlichte, ganz: Der Daemon lieferte die Seite unter `/` aus, und alles, was
   die Seite neben sich sucht (Netze der Micro Duck, Modul des Lehrers, Icons), fragte sie darum an der falschen
   Stelle (404); die Klassen der eingebauten Level und der Compiler waren gar nicht auf der Ente – Play hätte dort
   auf einen Compiler gewartet, den es nicht gab. Jetzt führt `/` nach `/editor/` (302, mit Anfrage), und der
   Installer spiegelt, was `robot/studio.txt` (CI: jede Datei mit SHA-256) nennt, geprüft gegen die Summe.
   `robot_install_test.sh` prüft es (einmal geholt, geänderte Datei kommt, falsche Datei kommt nicht und wird
   genannt), `robot_panel_e2e.mjs` an der Seite der Ente (nichts mit 4xx, Play startet sofort). Die Isolation der
   Seite (COOP/COEP) sendet der Daemon nur, wo ein Browser sie annimmt (https, das Board selbst); im Netzwerk über
   http meldete der Browser sie als Fehler. Nicht geprüft: auf dem Board selbst, wie lange das erste Holen dauert.
   Das Gamepad am Board ist einstellbar (`KERN_ROBOT_PAD`: leer das erste `/dev/input/js*`, ein Pfad, `none`): Der
   erste ganze Lauf von `robot_panel_e2e.mjs` in der CI schlug fehl – ab Start der Karte wurde der Ente Laufen
   befohlen, bevor etwas berührt war, und „Gamepad“ hatte seinen Haken. Nachgestellt mit einer Pipe als Joystick,
   dessen Stick in Ruhe nach vorn steht (`pad_on_the_board`, `robot_daemon_test.py`): genau dieses Bild; mit `none`
   steht die Ente. Die Enten der Tests lesen kein Gamepad des Rechners; der Browser-Test nennt, welche Joysticks der
   Rechner hat. Dass der Runner der CI so ein Gerät hat, zeigt erst dessen nächster Lauf.
   Der zweite Lauf in der CI bestätigte es („this computer's joysticks: js0 (Microsoft Vmbus HID-compliant Mouse)“,
   Karte und Stick dort grün) und scheiterte neu: Die Seite der Ente, aus dem Netzwerk über http geöffnet
   (http://10.1.0.44), hatte in drei Minuten kein `window.KernStudio`. Ursache offen – lokal startet sie, auch mit
   Build-SHA und einem `build.json` eines anderen Builds daneben; Ali meldete am selben Tag von der echten Ente über
   http „Starting the engine“ ohne Ende. Der Test sagt seitdem, wohin die Seite ging, worauf sie keine Antwort
   bekam, was sie protokollierte und zeigt (`watched`, `studioUp`).
   Ein Drop-in, das den Befehl des Dienstes ersetzt (auf Chris' Ente `auto-rise.conf` eines geänderten Daemons mit
   `--single-rise`: der veröffentlichte Daemon endete mit Exit 2, die Ente war offline), legt der Installer beiseite
   (`/var/lib/kern-robot/set-aside`) und sagt es; der Daemon nennt eine unbekannte Option beim Namen.
   `robot_install_test.sh` prüft beides.
   Der Stick braucht eine Seite, die mindestens zweimal je Sekunde an die Reihe kommt (der Daemon lässt 0,5 s nach
   der letzten Nachricht los – so gewollt: eine hängende Seite lässt die Ente stehen). Auf Software-GL gemessen
   (zwei Kerne): 9 bis 14 Nachrichten in 1,1 bis 3,7 s statt zehn je Sekunde, die Ente läuft dort in Stücken;
   `robot_panel_e2e.mjs` prüft darum am Daemon (eigene Verbindung), was der Ente gesagt wird. Auf einem Telefon mit
   GPU ist es nicht gemessen. Außerdem: Der Schritt „Servo-Nullpunkte“ ist eine Liste von drei Dingen mit je einem
   Knopf (vorher ein Absatz von 306 Zeichen), die Gangarten heißen, was sie tun („Ein Netz: läuft, steht, steht
   auf“), und „Kopieren“ geht auch auf der http-Seite der Ente im eigenen Netzwerk (dort gibt es kein
   `navigator.clipboard`; vorher tat der Knopf nichts und sagte nichts).
   Die IMU-Platine und ihr Platz (24.12.2026): Auf Chris' Ente meldete das Panel „IMU board: no answer“, obwohl
   die Platine (ID 200, Firmware 6.0, Modell 0.242 – „FT6“) auf einen Ping antwortet: Sie antwortet in der
   Sammelabfrage nur als erste ID, der Daemon fragte sie als letzte (so antwortet die Firmware der Replik). Der
   Fix dafür lag seit dem 21.12. nur in mags lokaler Kopie (/opt/kern-lehrer, uncommittet, mit vielen weiteren
   Änderungen) und im Binary auf der Ente; der Installer ersetzte es durch das veröffentlichte ohne ihn. Jetzt
   findet der Daemon den Platz am Bus (`find_imu_place`, `ImuPlace` in `kern/include/kern/robot/robot.h`: je zehn
   Abfragen an beiden Plätzen, beim Start und wenn die Platine drei Sekunden schweigt) und sagt ihn. Geprüft am
   Simulator mit beiden Arten von Platine (`robot_finds_where_its_imu_board_answers`, `imu_board_places` in
   `robot_daemon_test.py`); an der echten Ente erst mit dem Hardware-Test des Branches.
   Was die Platine antwortet, wird geprüft, bevor es benutzt wird (Chris: „Das, was die IMU liefert, muss geprüft
   sein … hundert Prozent korrekt“; „Prüfung + Tests an genau dieser FT6-Quelle ausrichten“): `ImuDecoder::decode_reply`
   nach den Regeln, wie die Quelle der Platine auf Chris' Ente sie hat – kissqy/microduck-kissqy,
   `microduck-hd1910/firmware/firmware/imu-source` (`ft_imu.c`, `ft_fast_sync.c`) und der Host
   `duck-control/src/feetech.rs`; die Tabelle mit Herkunft jeder Regel steht in `kern/docs/roboter.md`. Gegenüber der
   ersten Fassung (jede wiederholte Probe abgelehnt) aus der Quelle gelernt: Statusbit 1 heißt bei FT6 „Probe älter
   als 30 ms beim Senden“; Bit 3 ist das Tempo des Lesers; der Host verlangt die Abfrage in 20 ms (50 ms mit den 30
   der Platine); und derselbe Zählerstand bei zwei nahen Abfragen ist kein Fehler (120 Proben je Sekunde) – Kern
   misst darum die Zeit, die der Zähler steht (über 30 ms: abgelehnt), statt Abfragen zu zählen. Die virtuelle
   FT6-Platine ist die Firmware nach ihrer Quelle (`VirtualImu::be_ft6`; `robot_virtual_ft6_board_is_the_firmwares_source`).
   Der Regler startet erst nach vier guten Abfragen über 60 ms; ein Takt ohne gültige Probe fragt das Netz nicht, 25
   davon beenden ihn mit dem Grund (`robot_takes_no_imu_data_that_is_not_valid_and_new`, `imu_data_is_checked`).
   An der echten Platine gemessen (Ali, 24.12.2026, Stand `66f2166`, nur der Platz): „the IMU board answers first in
   the sync read (10 of 10 there, 0 of 10 last)“, die Suche zeigt Firmware 6.0, Modell 0.242. Die Prüfung der Antwort
   ist an der echten Platine noch nicht gelaufen; offen ist dort vor allem, wie lange Kerns Sammelabfrage auf der
   Radxa dauert (Grenze 20 ms) – das Panel „Laufen“ zeigt `tick_ms`. Aus mags Fassung **nicht** übernommen: was sie am
   Daemon änderte (`--single-rise`, `--max-rise-failures`). Regel daraus: Was auf einer Ente läuft, kommt aus diesem
   Repository – ein Fix, der nur auf mag liegt, ist beim nächsten Installieren weg.
   **Geführte Kalibrierung** (25.12.2026; Chris: „zurück auf manuelle Kalibrierung, aber … sauber Schritt-für-Schritt
   geführt“, „alle sind steif, nur einer nicht“, „die Ausgangslage soll der hängende Kopf sein“, „für jedes einzelne
   Gelenk will ich manuell bestätigen, nur das Hängen am Anfang nicht“): Panel, „Kalibrieren“, bildschirmfüllend. Die Ente
   hängt am Kopf, nach zehn Sekunden friert alles ein; dann ist je ein Gelenk frei, mit Bild, Festmachen, Feinstellen um
   Viertelgrade, Bestätigen; am Ende Tisch und IMU. Den Schritt hat der Daemon (`struct Guide`, Op `guide`), geschrieben
   wird erst am Ende (`kern/docs/kalibrieren.md`). Eine echte Ente ohne 15 gesetzte Nullpunkte startet nicht. Geprüft an
   der virtuellen Ente (`guided_calibration`) und im Browser in Telefongröße; an der echten Ente **nicht** – dort zeigt sich, wie
   genau eine Hand trifft. Verworfen und nicht wieder aufnehmen, außer Chris verlangt es: Gelenke gegen ihre Enden drücken
   (die Kopfdrehung hat keinen Anschlag, auf der echten Ente verdrehte es das Kabel) und die Kalibrierung mit Kamera.
   Steif prüfen vor dem Laufen (25.12.2026): „Nullstellung halten“ und „Stehposition halten“ auf der Karte
   (`hold_pose`, `kern/docs/roboter.md`); an der virtuellen Ente geprüft (`stiff_before_it_walks`), an der echten nicht.
   Kalibrierdatei (24.12.2026; an Chris' Ente: Walk antwortete „the calibration file does not allow motion yet“, in
   der Datei standen beide Freigaben auf true, und der IMU-Assistent zeigte die Werks-Einbaulage 0,7071 0 0,7071 0):
   Kern las die Datei Zeile für Zeile und kannte nur `[[joints]]`-Blöcke. Die FT6-Laufzeit (kissqy/microduck-kissqy,
   `firmware/packaging/hd1910-calibration.robot.toml`) schreibt dasselbe TOML als eine Zeile `"joints" = [{ … }]` mit
   Schlüsseln in Anführungszeichen: An dieser Originaldatei gemessen meldete der alte Leser „the file has 0 joints, 15
   expected“, der Daemon nahm die Werkskalibrierung, sagte „nicht freigegeben“ – und schrieb beim nächsten Speichern
   (Richtung, Einbaulage) die Werkswerte über die Datei (Test gegen den alten Daemon: 14 Fehler). Jetzt liest
   `parse_calibration` TOML (beide Formen; kissqys vier Kalibrierdateien gelesen), und eine Datei, die da ist und
   nicht gelesen werden kann, heißt so, mit Grund: nichts wird nach Werkswerten bewegt, nichts über sie geschrieben
   (`Daemon::cal_unread`, `unread()`; `kern/docs/roboter.md`, „Kalibrierdatei“). Ob Chris' Datei diese Form hat, ist
   nicht gesehen (Alis Ausgabe von `hello` stand noch aus); gesichert ist: die veröffentlichte Form der FT6-Laufzeit
   wurde nicht gelesen.
   SSH-Schlüssel (24.12.2026; Ali kam nicht mehr aufs Board: „Permission denied (publickey)“ für jeden Schlüssel):
   Nach „Entfernen“ im Panel gehörte `authorized_keys` root (neue Datei des Daemons, Modus 600) – der Nutzer des
   Boards konnte seine eigenen Schlüssel nicht lesen, ssh lehnte alle ab, auch die verbliebenen. Gemessen (Daemon als
   root): nach Hinzufügen gehört die Datei dem Nutzer, nach Entfernen root; ein Schlüssel, der schon da ist, wird
   abgewiesen, bevor etwas repariert wird, ein neuer repariert. Jetzt gehören Ordner und Datei nach jedem Schreiben
   wieder dem Nutzer (`keys_to_their_user`); `robot_daemon_test.py --keys` prüft es als root (CI: Job
   `robotd-arm64`). Ob das auf Chris' Ente die Ursache war, ist nicht nachgesehen – dort war niemand drauf.
   Ein Gerät steuert (24.12.2026; Chris: „Es muss nur eine Wahrheit geben“ – „einen zentralen Punkt, wo man die
   Ente startet, stoppt“): Der Daemon ist die Wahrheit, die Karte der Ort, und die Steuerung hat genau eine
   Verbindung (`Daemon::driver`, `reads_or_stops` in `kern/tools/kern_robotd.cpp`): Lesen und Stoppen darf jede, alles
   andere nur die steuernde; `take` übernimmt (der Befehl davor endet: die Ente steht), und ist das steuernde Gerät
   weg, ist die Steuerung frei und die Ente steht. Vorher durfte jedes verbundene Gerät alles, der letzte Befehl
   galt, und ein per Schieber gesetztes Tempo lief weiter, wenn die Seite zuging. Geprüft: `one_driver`
   (`robot_daemon_test.py`, zwei Verbindungen) und im Browser mit zwei Seiten (`robot_panel_e2e.mjs`); an der echten
   Ente nicht. Eine laufende Kalibrierung überlebt den Wechsel (eine neu geladene Seite macht weiter); ablesen
   und stoppen darf sie jedes Gerät.
   Updates auf der Karte (25.12.2026; Chris: „oben, wo dominant Start steht … sonst übersieht man die Updates …
   inklusive Versionsnummer ist und soll“): Die Karte sagt die Version der Ente und bietet eine neuere mit einem Knopf
   an. Die Version ist eine Zahl, die mit jedem Merge wächst (`kern/tools/build_version.sh`), und steht im Daemon selbst:
   Vorher galt die `build.json` neben ihm, und das Panel sagte „aktuell“, während noch der alte Daemon lief
   (`kern/docs/roboter.md`, „Updates“). Geprüft an der virtuellen Ente mit nachgestelltem systemd; an der echten nicht.
   Ohne Neuladen (25.12.2026; Chris: „ohne manuellen Page-Refresh“): Das Panel sucht jede Minute, beim Zurückkommen und
   mit dem Netz nach einer neuen Version (vorher nur beim Verbinden). Eine Verbindung, auf der nichts mehr kommt, baut es
   selbst neu auf (`watchConnection`). Ein Update gilt als fertig, sobald ein anderer Build spricht als vorher, und jedes
   Gerät folgt ihm (`updating` im Zustand). Die Seite selbst wartet mit ihrer eigenen neuen Version, solange die Ente sie
   braucht (`RobotPanel.busy`), fragt den Server unmittelbar vor dem Laden noch einmal und öffnet das Panel danach wieder.
   `robot_panel_e2e.mjs` prüft beides.
   **Schutz** (26.12.2026; drei Prüfungen des Stacks durch ChatGPT, 38 Punkte, jeder am Code nachgesehen; Chris: „alles
   sauber gefixt, bevor an der echten Ente getestet wird“): `kern/docs/roboter.md`, „Schutz“, nennt, was gilt. Kurz: ein
   Wächter über allem, was hält (Akku, stumme Servos, Fehlerbits, stehender Regler), „Alle loslassen“ an alle 15 mit
   Rücklesen, ein Tor vor jeder Bewegung, Kalibrieren ganz oder gar nicht, eine Sache bewegt sie (`start_brain`), ein
   Fahrbefehl gilt 0,5 s (`drive`), kein Update unter einer steifen Ente, kein Neustart nach misslungenem Aufstehen ohne
   Start, der Regler wartet auf kein Programm (`outside`). Zwei Punkte sind Absicht und bleiben: der Wert am Zeitende einer
   Episode (genau wie rsl_rl 5.0.1, das Pollen nutzt), und in der Simulation der Neustart nach dem Aufstellen (Pollens
   Daemon). Geprüft an der virtuellen Ente; **an der echten ist davon nichts gelaufen**. Hängt das ganze Board, lässt
   niemand los: Schalter in die Akkuleitung.
   **Ein Gelenk nachstellen** (26.12.2026): aus der steifen Nullstellung, ohne die ganze Kalibrierung (`op: "guide"`,
   `do: "fix"`, `kern/docs/kalibrieren.md`). Geschrieben werden nur die angetippten Gelenke; geprüft an der virtuellen Ente
   (`robot_daemon_test.py`, Telefontest des Panels), an der echten nicht.
   Die Karte führt der Reihe nach: kalibriert → „Stehposition halten“ → wiegen → Start. Vorher sagte sie nach dem
   Kalibrieren und in der Stehposition „Drück Start“, auch wenn niemand das Gewicht gemessen hatte.
   **Der schwere Kopf** (überholt: gewogen sind es 275 g, siehe „Gewogen statt geraten“; 27.12.2026; Chris: „der Kopf ist wesentlich schwerer … haut sie auf den Hinterkopf“): Gewicht und
   Schwerpunkt des Kopfes stehen im Profil (`robotHead`, `robotHeadForward`, `robotHeadUp`); bis er gemessen ist, zieht das
   Training sie je Ente (`robotHeadSpread`, `robotHeadPlace`), der Schwerpunkt um 5 mm hinter dem des Modells (Chris:
   „leicht Richtung Hinterkopf“). Seine Ente ist `kern/servos/hd1910-chris.json`; dass `kern_lehrer` den Schwerpunkt aus
   der Datei nimmt, prüft `kern/tests/lehrer_profil_test.py` (vorher zählte er nur von der Kommandozeile). Das eingebaute
   velstand und der Läufer fallen mit so einem Kopf, der Aufsteher der Gangart alpha steht auf (`kern/docs/eigene-ente.md`,
   Schritt 6). mag trainiert dafür Aufstehen, dann Laufen (`mag-auftrag.json`). Das
   Laufen begann am Ende der Lehrpläne (`curriculumFrom` 2000): von vorn verlernte der Läufer zuerst das Gehen (Lauf
   `ae27c2f9`, Runde 500: -0,057 m/s, Runde 758 wieder 0,221; `kern/docs/lehrer-mag.md`). Dieser Lauf (`3b8c5827`) ging aus
   dem Stand nicht los: das Drehen schon ab Runde 125 nicht mehr, vorwärts nur zeitweise. Die Prüfungen 500, 1000 und 1500
   fielen durch. **Gemessen (28.12.2026, `kern/docs/lehrer.md`, „Anlaufen aus dem Stand“):** Gestreut läuft und dreht das
   Netz. Still und sauber, wie die Ente in Prüfung, Studio und virtuellem Daemon steht, tut es das nicht. Im Training kam diese
   Ente nie vor. Seitdem gilt:
   - Der Kreisel geht überall durch den Median, wie der Daemon ihn dem Netz gibt (`game::median_of_three`): im Training,
     in der Prüfung und im Studio. Die Schwerkraft gibt der Daemon ungefiltert (er reicht die Lage).
   - `cleanShare` (`--sauber-anteil`) legt einen Teil der Episoden auf die saubere Ente.
   Der Dauerauftrag ersetzte `3b8c5827` zuerst durch Vergleiche zu 500 Runden ab `velocity_hd1910`. A (Lehrpläne von
   vorn, ein Fünftel sauber, Lauf `3d6b8f77`) endete bei Runde 500 ohne Prüfung: Im Stand drehte die Ente 0,61 rad/s,
   vorwärts lief sie 0,01 m/s. Solche Läufe enden mitten in den Lehrplänen und haben kein Ende, das sich prüfen lässt.
   Das verstößt gegen die Arbeitsweise oben. Was seit dem 29.12.2026 gilt, steht oben („Nur Pollens Training, mit den gewogenen Werten“). Bis das neue Netz bestanden hat, fährt alpha `velocity_hd1910.onnx`. Seit dem 31.12.2026 fährt sie `velocity_hd1910-chris.onnx` („Stand“). Chris: „zu viel Schwung direkt
   nach hinten – jedes Mal“ – die Simulation zeigt es: Kopf wieder am Boden, nachdem sie stand, bei velstand in 16 von 64, beim
   Aufsteher in 6 von 64 (`--eval` zählt es, `StandupTrial::struck`; es gehört nicht zum Urteil). Chris dazu: nie
   stehen geblieben. Mit dem ganzen Regler des Daemons gerechnet (27.12.2026, `kern/docs/eigene-ente.md`): velstand trägt den
   Kopf bis 370 g und kippt ab 380 g nach hinten (400 g: 2 von 24 oben); alpha steht bis 420 g 24 von 24 auf und läuft mit
   400 g 16 von 16. Mit schwerem Kopf also Gangart alpha. Der Daemon merkt sich die Gangart.
   Das erste Netz dafür (Lauf `2e3a6e38`, Runde 500, 27.12.2026) steht auf `hd1910-chris` in 64 von 64 auf, ohne Aufschlag;
   es kommt im Panel über „Netz aus Datei“ auf die Ente. (Netze vom Browser kamen vorher nie an: Ein Browser schickt große
   Nachrichten in Stücken, der Daemon nahm nur ganze.) Akku, Reibung, Spiel, Nullpunkte bis 6° und Verspätung allein
   erklären „jedes Mal“ nicht. Vorzeichen, Achsen und Maßstab des kissqy-IMU-Boards stimmen mit dem Decoder überein (in seiner
   Firmware nachgelesen). Sein Profil zieht den Kopf von 335 bis 425 g. Sein Profil trainiert darum mit `sensorDelayMax` 0,04 s und `sensorFilter`; auf dieser Ente
   schlägt der eingebaute Aufsteher in 26 von 64 auf, ein neuer muss deutlich darunter liegen. **Nicht gemessen:** wie spät die
   Messwerte auf seiner Ente wirklich kommen – das zeigt eine Aufzeichnung des Geists beim Aufstehen. Als Nächstes: die gemessenen Zahlen in sein
   Profil (die Stufen dann mit dem Lauf weiter statt `startFrom`), der fertige Läufer auf die Ente; danach velstand, sobald
   sein Aufsteher auch als Lehrer besteht (`--als-lehrer`). Eine Messung über die Waage mit vorgebeugtem Hals war Chris zu
   umständlich und zu ungenau und ist nicht im Stack.
   **Ein Gelenk, das gegen etwas drückt, gibt allein nach** (27.12.2026; Chris, als Servo 11 zu viel Strom meldete und die
   ganze Ente losließ: „zu restriktiv“): ohne Regler bekommt es sein Ziel dort, wo es steht (`ease`, `kern/docs/roboter.md`
   „Schutz“), die anderen halten.
   **Beim Festmachen lief ein Gelenk los** (26.12.2026, an Chris' Ente: linkes Bein stößt vor, Kopf dreht sich herum): Der
   HD-1910 meldet ganze Umdrehungen (Register 18, Bit 4), nimmt Ziele aber nur zwischen seinen Winkelgrenzen an (Feetechs
   Handbuch); der simulierte Servo kannte das nicht und tut es jetzt. `ServoOps::one_turn` und `hold` fangen es ab und
   lassen los, was trotzdem läuft. Dass es an seiner Ente diese Ursache hat, ist aus dem Handbuch geschlossen, nicht an
   ihren Servos gemessen.
   **Das Panel am Telefon** (26.12.2026; Chris mit Bild: „nur noch so ein Panzerschlitz … warum ist Kalibrieren nicht gleich
   oben“): Auf 390 × 684 ließ die stehende Karte 90 px für alles andere. Jetzt hat das ausgeklappte Roboter-Panel die ganze
   Fläche, stehen bleiben nur Zustand, Start, Stopp und Alle loslassen, darunter „Kalibrieren“ als erster Knopf; die
   Kalibrierung behält den Bildschirm, bis man sie schließt, und ihr letzter Knopf ist der nächste Schritt.
   `robot_panel_e2e.mjs` misst den Platz auf zwei Telefongrößen.
   **Fest und frei nur mit Rückmeldung** (26.12.2026, zwei Punkte aus der nächsten Prüfung, am Code bestätigt): Das
   Freigeben eines Gelenks bei der Kalibrierung und jedes Festmachen waren je ein Paket ohne Nachlesen. Jetzt liest der
   Daemon Register 40 zurück und sagt es bis zu dreimal (`ServoOps::hold`, `free`); ein Gelenk, das nicht loslässt, wird
   niemandem zum Drehen gegeben. `torque_on_aligned` bleibt Byte für Byte die des Studios. Geprüft an der virtuellen Ente
   (`virtual_stuck`) und mit verlorenen Paketen am Bus (`robot_on_and_off_are_what_reads_back`), an der echten nicht.
   Vor dem ersten Start Pflicht: Schalter in der Akkuleitung, jede Zelle einzeln gemessen, Not-Aus ausprobiert, Gewicht
   gemessen, gegen Umfallen gesichert (`kern/docs/eigene-ente.md`, Schritt 10).
   **Training wie bei Pollen** (26.12.2026, aus denselben Prüfungen): Der Encoderfehler wirkt auf Beobachtung und Ziel
   (mjlab `JointPositionAction`), der Lerner vergleicht mit der Policy, die gehandelt hat (rsl_rl `PPO.act`), die IMU ist so
   spät wie gezogen, der ONNX-Leser lehnt ab, was er nicht rechnet, und jedes Netz des Lehrers läuft auf der Ente wie
   trainiert (vorher ging `alpha_stand` durch Pollens Tiefpass). Die drei eingebauten Netze bestehen damit unverändert
   (`kern_lehrer --eval`: velstand 0,219 m/s, 1 von 32 Stürzen, auf 64 von 64; Laufen 0,241 m/s, 0 von 32; Aufstehen 64 von
   64): Ein Nachtraining braucht es deshalb nicht. Ob der Lerner nun besser lernt, ist nicht gemessen (43 Runden mit 128
   Enten: kein Unterschied). mag baut den neuen Trainer von selbst; beide Stufen sind beendet, es beginnt nichts.
   **Wo das Gewicht sitzt** (26.12.2026; Chris: „Wo gebe ich das ein? … damit das Training wirklich genau funktioniert“): zwei
   Zahlen einer Küchenwaage im Panel (ganz, und unter den Fußspitzen der steifen Ente) geben den Schwerpunkt
   (`ServoProfile::robot_toes`, `game::duck_balance`, Daemon `weight {toes_kg}`), „Für diese Ente trainieren“ stellt den Lehrer
   damit ein (`useRobot`; mag: `robotToes`, `kern_lehrer --zehen`). velstand steht im Lehrer jetzt zur Wahl; ein velstand-Lauf auf
   mag war dort bis dahin „Invalid MAG job“. Gemessen: Das eingebaute velstand besteht nur von 2 mm hinter bis 6 mm vor
   dem Schwerpunkt des Modells (`kern/docs/eigene-ente.md`, Schritt 6) – auf Chris' Ente vor dem ersten Start messen.
   Offen: ob ein Training einen weit verschobenen Schwerpunkt ausgleicht; die Höhe des Schwerpunkts wird nicht gemessen.
7. Die Messfahrt aus dem Panel (heute nur `kern_robotd --messfahrt` auf der Kommandozeile): als Schritt des
   ersten Starts, nur mit genau einem Servo am Bus.
8. Der Zwilling, live (Chris, 23.12.2026: die echte Ente in der Simulation sehen, ihren Geist halbtransparent
   daneben, die Differenz speichern; ohne CSV, ein Ablauf, mit der Position im Raum). Schritt 1 **erledigt**
   (24.12.2026): `kern_robotd` schickt auf `op: "twin"` jeden Takt des Reglers als Nachricht – Gelenke,
   Geschwindigkeiten, Ziele, Lage, Drehrate, Spannung, die 61 Beobachtungen und 14 Aktionen; dieselben Zahlen wie das
   Roboter-Log (`robot_daemon_test.py`, an der virtuellen Ente). Offen: Schritt 2, Kern Studio setzt die echte Ente
   aus diesen Takten in die Szene und lässt den Geist – die Simulation mit denselben Aktionen
   (`set_walker_external`, `set_walker_action`), in kurzen Abständen wieder an die echte Lage gesetzt – daneben
   laufen und speichert die Differenz je Gelenk und Achse; Schritt 3, die Position im Raum von außen (Kamera und
   Marker), verbunden mit IMU und Gelenken. Die echte Ente bleibt aus, bis Schritt 2 an der virtuellen läuft.

9. M18 (26.12.2026): Optionaler Bewegungs-Interlock im Daemon, beschrieben in
   `kern/docs/roboter.md`. Virtueller Bus mit beiden IMU-Positionen, Freigabe und Sperrfällen
   in `kern/tests/interlock`. Der echte Roboter bleibt aus. Zeitverhalten, mechanische Grenzen,
   Abschaltung und Wiederanlauf müssen am gesicherten Prüfstand nachgewiesen werden.
10. Der Vergleich von Netzen über gestreute Läufe als Werkzeug des Repositorys: heute eine lokale Fassung der Prüfung mit den Bedingungen des
    Trainings (dieselbe Saat je Lauf für jedes Netz; Belohnung, Drall geradeaus, Stürze, im Paar verglichen). Sie fasst den Trainer an und kommt
    darum erst, wenn kein Training des Dauerauftrags rechnet.
11. Das Laufen `hd1910-chris` ist beendet (31.12.2026), seine Runde 8000 ist der Läufer der gebauten Ente („Stand“). Als Nächstes das Aufstehen (zweite Stufe, oben).
    Danach velstand als dritte Stufe: Lauf-Lehrer ist der Läufer der gebauten Ente, `kern/policies/velocity_hd1910-chris.onnx` (Chris, 31.12.2026) –
    nicht das zuletzt bestandene Netz auf mag, das `teachers()` in `kern/tools/lehrer_remote.py` heute nähme (Runde 8500). Der neue Aufsteher wird
    Lehrer erst, wenn er auch als Lehrer besteht (`kern_lehrer --eval … --task velstand --als-lehrer`).
    Die Stufe ist noch nicht geschrieben.
12. Ein anderer Rechner für mag (30.12.2026, geprüft, nicht ausgeführt): Der Trainer, ohne `-march=native` auf einem anderen Prozessor gebaut, hat
    dieselbe Kennung (`kern/tools/trainer_id.sh`: `5976f021…`). Ein Training geht dort von seinem Stand weiter; mit einer anderen Zahl von Workern
    mit frischen Enten (`--weiter-von`: Netz, Optimierer, Normalisierung und Rundenzähler bleiben). Vorher den Dienst und den Timer über systemd
    beenden, nicht über Stopp oder Pause des Trainings (die gelten als Wort des Nutzers: es ginge nicht von selbst weiter); im Protokoll steht danach „resumed at iteration“ oder „going on from“, nie „from scratch“.

## Renderer im Studio und im Spiel (27.12.2026)

- Bei Höhennebel verwenden Himmel und Oberflächen dieselbe Streufunktion im linearen HDR-Licht.
  Die Sonnenkarte liefert die Sichtbarkeit im Raum. Der Durchlauf in `gfx/volume.cpp` integriert
  die Beiträge in zwölf Tiefenabschnitten mit je vier Abtastungen. Vier Kacheln einer RGBA8-Textur
  enthalten überlappende Stützstellen. Eine Abfrage genügt je Fragment. Das Raster umfasst höchstens
  192 × 108 Strahlen. Bei gleicher Sicht, Projektion, Dichte und wiederverwendeter Schattenkarte
  bleibt die Textur gültig. Für Nebenansichten, Orthografie und eigene Projektionen entfällt der
  Durchlauf. Ohne Höhennebel gilt weiterhin FogExp2.
- Für diffuses Licht wertet GTAO pro Schnittrichtung die HDR-Farben der beiden Horizontpunkte
  gewichtet nach ihrem verdeckten Raumwinkel aus. Sichtbarkeit und Licht nutzen dieselben
  Tiefenproben und Filtergewichte. Zwei zusätzliche RGBA8-Texturen in AO-Auflösung entstehen
  erst bei Bedarf. Grenzen sind der Bildrand, verdeckte Flächen, der AO-Radius und die Näherung
  des diffusen Rückstrahlvermögens durch die Helligkeit. Kein rekursiver Lichttransport.
  Ohne AO, auf Stufe low und bei einer separaten Waffenkamera entfällt dieser Beitrag.
- Vier neue WebGL2-Tests ohne Stadt laufen in der Studio-CI. `sun_volume.mjs` verschiebt ein Dach
  über einem schwarzen Empfänger und prüft das Licht in der Luft, Wiederverwendung und Abschalten.
  `diffuse_bounce.mjs` vertauscht rote und blaue Lichtquellen an einer matten Fläche und prüft
  Reichweite, Metall, Qualitätswechsel und verschiedene Auflösungen. `mask_shadows.mjs` prüft
  die Löcher einer Textur im Schatten, den Cache, Instanz-Deckkraft und Löschen der Textur.
  `deferred_lighting.mjs` vergleicht direktes und verzögertes Beleuchten bei Punktlicht,
  Metall und selbstleuchtendem Material und prüft den Wechsel bei Transparenz.
  Aufruf wie bei `reflections.mjs` unten.
- Für opake Hauptansichten mit HDR erfolgt die Tonwertabbildung im Ausgabeschritt. Die erste
  Farbtextur enthält dann die interpolierte Oberflächennormale für Spiegelungen (oktaedrisch,
  12 Bit je Achse). Das spart einen zusätzlichen Anhang. Der Test `reflections.mjs` ändert die
  Normale bei fester Geometrie. Transparenz, separate Waffenkamera, abweichende Farbkorrektur
  und FogExp2 benötigen weiter die Ausgabefarbe. Dort stammen die Normalen aus dem Tiefenbild.
- Bei anhaltender Last und mehreren opaken Meshes nutzt die perspektivische Hauptansicht mit
  AO ihre drei vorhandenen Farbziele für Grundfarbe und Metallanteil, Emission und Rauheit,
  Normale und Glasanteil. Ein Vollbilddurchlauf berechnet die Beleuchtung aus diesen Daten
  und der Tiefe. Er nutzt dieselben GLSL-Funktionen wie der Forward-Pfad und wendet GTAO direkt
  auf indirektes Licht an. Für Bloom entsteht bei Bedarf ein RGBA16F-Ziel (8 Byte pro Pixel).
  Bei abgeschaltetem Bloom schreibt der Lichtdurchlauf direkt auf die Ausgabe. Bei Transparenz, eigener
  Projektion, deaktiviertem AO oder fehlendem Ziel bleibt der Forward-Pfad aktiv.
- Die Lastregler für Bloom und GTAO zählen auch anhaltende Bildzeiten ab 200 ms. Verborgene
  Seiten und Pausen über einer Sekunde setzen die Messung zurück. Der native Test
  `renderer_adaptive_post` prüft 250 und 1250 ms, der WebGL-Test den direkten Ausgabepfad.

- Ab sechs Punktlichtern pro Draw begrenzen je 16 Abschnitte entlang X, Y und Z die Lichtschleife
  pro Pixel. Die exakte Entfernung und die Reihenfolge der Lichtsumme bleiben erhalten. WebGL2
  vergleicht 16 Lichter mit vier disjunkten Referenzgruppen, auch nach einer Verschiebung.
- `node kern/tests/e2e/city_frame_time.mjs <URL-alt> <URL-neu> [night|day]` vergleicht zwei Studio-Builds
  in derselben Straße bei Nacht mit 16 Punktlichtern oder bei Tag ohne Punktlichter.
  36 Bildpaare bei 640 × 360, abwechselnde Reihenfolge,
  Median und P95 einschließlich synchronem Auslesen. Die Zeiten unter SwiftShader sagen nichts
  über die Bildrate auf dem Telefon aus.
- Der HDR-Ausgabeschritt glättet Kanten und verfolgt Spiegelstrahlen im vorhandenen Tiefenbild.
  Nicht sichtbare Treffer bleiben bei der Umgebungsbeleuchtung. Bei knapper Bildzeit entfallen
  zuerst die Strahlenverfolgung, der diffuse Lichtübertrag und das Sonnenvolumen, dann die Kantenglättung.
  Das Ziel sind 60 Bilder/s. Die Steuerung nutzt Bildabstände und verfügbare GPU-Zeiten der Hauptansicht.
  Nach mindestens zwei Sekunden Reserve kehren die Effekte einzeln zurück. Fenster, Beläge und
  Baumkronen verwenden den vorhandenen Geometrie- und Materialpfad der Stadt. Eine gemeinsame
  Baumkrone besteht aus einem Kern und 18 Zweigflächen. Kamera und Sonne verwenden den gleichen
  Alpha-Test für Masken. Die Blätter teilen sich eine mipgefilterte 512 × 512-Textur je Stadt.
  Die ebene Fahrbahn hat längere Segmente. Pro Stadt liefert eine
  mipgefilterte 512 × 512-Textur den unbemalten Fassaden Fugen, Rahmen, Glas und Raumlicht.
  Diese Details bleiben auch bei niedriger Qualität erhalten. Bemalte Teile behalten ihre Material-UVs.
  Beide Shader-Varianten werden beim Start mit Erweiterungen kompiliert. WebGL verwendet
  beim Wechsel die Uniform-Adressen pro Programm erneut, bis es neu gelinkt wird.
- `node kern/tests/e2e/reflections.mjs http://127.0.0.1:8771` prüft Farbumkehr und Rauheit in
  WebGL2 ohne Stadt. Ein schwarzer Treffer ersetzt die helle Umgebung auch ohne GTAO.
  Der Vergleich nutzt die Himmelsfunktion des Hauptshaders und braucht dazu kein drittes Farbziel.
  `renderer_frame_budget` prüft die Zeitsteuerung.
  Die Kosten auf physischer Mobilhardware sind noch offen.

- Punktlichter werden vor dem Zeichnen je Mesh auf Reichweite geprüft. Die gemeinsame Hüllkugel
  umfasst alle Instanzen. Für Skinning und bei ausgeschalteter Sichtprüfung gilt die Kameraliste.
  Die Reihenfolge bleibt gleich. Die Webanbindung reserviert für beide Felder je 16 Plätze wie
  die Wasm-Schnittstelle und nimmt auch die bisherigen Felder mit sechs Plätzen an.
- Browserprüfung am aus dem Stammverzeichnis ausgelieferten Build mit
  `node kern/tests/e2e/forward_lights.mjs http://127.0.0.1:8771` (optional als zweites Argument
  die URL des Kern-Moduls). Vergleicht in WebGL2 dieselben Flächen mit und ohne Lichtfilter,
  auch nach einem Wechsel des Formats und der Lichtposition.

- Sonne und Punktlichter verwenden dieselbe GGX-Funktion. Die Himmelsreflexion berücksichtigt
  Mehrfachstreuung. Die Normalenableitungen verbreitern Glanzlichter bei kleinen Bilddetails.
  Die Kamera schließt Lichtkugeln außerhalb des Sichtvolumens aus. Die Liste im Spiel bleibt gleich.
- Ohne GTAO entfallen das dritte Farbziel und seine Schreibzugriffe. Nach anhaltender Überlast
  gibt Bloom die Unschärfeziele frei. Braucht auch GTAO kein Bild, zeichnet Kern direkt.
  Beide Effekte kehren bei anhaltender Reserve bis zum gewählten Profil zurück.
- `python3 kern/tests/forward_gpu.py` prüft auf Mesa den produktiven Shader im weißen Lichtfeld,
  den Anteil des indirekten Lichts und die Übereinstimmung der Lichtquellen. Native Tests mit
  Filter `renderer` prüfen die Umschaltung und die Ressourcen. Keine neuen öffentlichen
  Schnittstellen oder Änderungen der C++-Notation. Messungen auf echter Mobilhardware stehen aus.

- Die GTAO-Streifen ab Zeile oder Spalte 1024 ließen sich auf Mesa auch auf einer freien Ebene nachstellen.
  Der Rückweg von der Texturadresse zur Pixelmitte entfällt. GTAO und Ausgabe nutzen dasselbe Raster,
  auch bei ungeraden Größen. Die Präzisionsstufen bleiben gleich.
- Die Sonne blendet Schatten nach der Tiefe im Kameraraum aus. Die Micro-Duck-Vorlage nutzt 12 statt 10 m
  Reichweite bei gleicher Kartengröße. Bestehende Level behalten ihren gespeicherten Wert.
- `python3 kern/tests/gtao_gpu.py` (Linux mit Mesa EGL/GLES und NumPy) prüft freie Flächen und Kontaktkanten.
  Auf llvmpipe bestanden 12 von 12 Fällen, zuvor 0. Offen sind der WebGL2-Test im Studio und der Zeitvergleich
  auf dem Telefon bei gleicher Kamera, Qualitätsstufe und Auflösung.

## Strang Blueprints und SpawnCity

Zuletzt fortgeschrieben am 26.12.2026 für Material-Drops im Studio. Was hier steht, ist gemessen oder im Code nachgesehen.

### Was Kern ist und was gilt

- Kern ist eine vollständige Engine (C++20, läuft als WebAssembly und nativ) mit Editor (Kern Studio). `kern/` ist die
  Engine, `kern/games/spawncity/` das Drohnenspiel SpawnCity. SpawnCity ist der Prüfstein: Was die Engine verspricht,
  muss dieses Spiel tragen.
- Ein Blueprint und sein C++-Text sind dasselbe in zwei Schreibweisen (`kern/docs/blueprint_cpp.md`): der Graph im Editor
  und eine Teilmenge von C++, verlustfrei in beide Richtungen, mit bitgenau gleichem Verhalten in jeder Stufe
  (Interpreter, JIT, C++-Klasse). Die Teilmenge bleibt schlank; sie darf wachsen, wenn es nötig ist. Keine Abkürzung,
  kein zweiter Weg daneben.
- Spiellogik muss man im Editor sehen und ändern können wie Blueprints in Unreal, und der C++-Text bleibt dabei gültig.
- Ein aus dem Projekt gebautes Spiel darf nicht langsamer sein als das von Hand geschriebene.
- Eine geänderte Spiellogik darf im Editor nicht in den Interpreter fallen; das Projekt soll schneller sein als die
  Quelle. **Beides ist noch nicht erfüllt** – daran wird gearbeitet (siehe unten).

### Stand

- Material-Drops im Studio (26.12.2026). Die Perspektive trifft bis zur hinteren Schnittebene
  (vorher nur 1800 m). Gesperrte Flächen und der Weltboden schützen die Teile dahinter vor Drops.
  `kern/tests/e2e/city_material_e2e.mjs` prüft in Chromium mit Maus und emuliertem Touch die Farben
  von Gebäude, Straße und zwei Bäumen, Undo/Redo und das Wiederöffnen einer heruntergeladenen
  `.klevel`-Datei. Die Grenzfälle für Entfernung und Sperre laufen mit der Maus und nativ.
  Ein echtes Touchgerät und die vollständige CI stehen noch aus.
- Material auf Teilen einer generierten Stadt (25.12.2026). Der Treffer behält das Quellobjekt aus
  Dreieck oder Instanz. `city_batches` trennt bemalte Teile, `city.materials` speichert ihre Presets.
  Finger ziehen die Kugel, am Text scrollt die Liste. Native Tests decken Straße, Gebäude und Baum ab.
  Straßen haben auf der Kreuzung nur eine Fahrbahnfläche (Y-Richtung), damit zwei Materialien
  nicht um denselben Pixel konkurrieren. Bei verändertem Grundriss können sich die Teilnummern
  verschieben. Materialzuweisung ändert weiterhin keine Reibung.
- Wetterwiese und Stadtmaterialien in C++-Notation 1 (25.12.2026). Sechs reguläre Gameplay-Knoten,
  alle im Szenario der Arena. Das Beispiel in `catalog.cpp` geht durch `logic::from_cpp`. Eine Fläche je
  Welt, Zustand bis Stop, keine laufende Übertragung des Wetterfelds. Siehe `kern/docs/studio.md` und
  `kern/docs/blueprint_cpp.md`. Lokal geprüft sind Rückübersetzung, Interpreter, generierte Klassen,
  ein Wasm-Modul mit nativem Host in Node und Box3D. Ausstehend sind Browser, Gerät und CI.
  Der isolierte Vergleich `logic_scan_like_c` scheitert unter glibc 2.41 auch im Ausgangsstand bei NaN.


Veröffentlicht: der Editor unter https://kernengine.de/editor/?project=spawncity, das Spiel unter
https://kernengine.de/kern/games/spawncity/web/index.html.

- Die Startseite kernengine.de (`site/index.html`) zeigt ein Buch, das blaue („Kern – Das Buch“), zweisprachig – so will
  Chris sie (16.12.2026: „wieder nur ein Buch, wie früher: das blaue. simple.“). Die Fassungen Grün und Gelb liegen
  weiter unter `kern/docs/buch-gruen`, `buch-gelb`; auf die Startseite kommen sie nicht zurück.
- Der Editor, ohne Link neu geöffnet, bringt mit dem Level der letzten Sitzung auch dessen Projekt zurück (seine
  Adresse auf der Seite steht in `kern-studio.last.v1`, gelesen wird neu von dort: `rememberLast`, `reopenLast`,
  `kern/web/studio/studio.mjs`). Vorher kam das Level allein: 0 Blueprints im Content Drawer (Chris, 16.12.2026).
  Die deutsche Ausgabe ist bei Amazon erschienen (Chris, 17.12.2026): Die Knöpfe bestellen, sie merken nicht mehr vor.
  Der Link sucht bei Amazon nach der ISBN (`AMAZON.de` in `site/index.html`); der Produktlink (…/dp/…) ist nicht
  bekannt – Amazon lässt sich aus der Arbeitsumgebung nicht lesen – und kann dort eingetragen werden. Die englische
  Ausgabe wird weiter per E-Mail vorgemerkt, bis `AMAZON.en` gesetzt ist.
- Das Spiel führt die Änderungen am gemeinsamen Renderer im Menü unter „Licht auf Lack und Metall“
  (25.12.2026). Der Eintrag beschreibt die Glanzlichter und die automatische Rückkehr der Effekte.
- SpawnCity ist ein Beispielprojekt des Editors (File › Example Projects): 35 Programm-Blueprints mit 27.699 Knoten,
  im Content Drawer als Graph und als C++ (`kern/games/spawncity/level/spawncity.kproject`).
- Die Blueprints eines Beispielprojekts liegen als C++-Klassen in einem Modul neben dem Editor
  (`tools/blueprint_module.sh`: `generated/spawncity.classes.wasm`, 4 MB); öffnet der Editor das Projekt, lädt er es in
  sich hinein (`KernModule.loadClasses`, `kern/web/kern.mjs`: LLVMs dynamisches Linken). Unverändert läuft SpawnCity im
  Editor darum so schnell wie das Spiel: Die Stadt steht im Viewport, Play spielt das Spiel.
- Blueprint-Editor (Chris, 16.12.2026): Ein Doppelklick auf einen Funktionsaufruf öffnet den Graphen der Funktion (ihr
  Blatt; bei einer Bibliothek deren Blueprint). Eine Zeile in My Blueprint behält unter dem Zeiger ihre Größe – vorher
  wurde ihr Hinweis ausgeblendet, eine mehrzeilige Zeile wurde niedriger, die Liste zitterte.
- Standard-Materialien (Chris, 24.12.2026: „Ein Standard pbr Material Pack fehlt … Material drag drop in scene“): 42
  Materialien in fünf Gruppen (`game::material_presets`, `kern/game/materials.h`) im Content Drawer unter Materials.
  Auf einen Actor im Viewport gezogen liegt eines auf dem Actor unter dem Zeiger, ein Klick (am Telefon: ein Tippen)
  legt es auf die Auswahl; je ein Undo-Schritt (`applyMaterial`, `Studio::apply_material`). Die Grundfarben der Metalle
  und von Beton, Asphalt, Erde, Gras, Sand, Schnee, Kohle sind die gemessenen aus Unreals Dokumentation (im Code
  genannt), Rauheit und die übrigen Farben sind gewählt. Ein Material ist, was `MaterialDesc` hat: Farbe, Rauheit,
  Metall, Leuchten, Deckkraft. **Nicht dabei:** Normal- und Rauheits-Texturen (der Renderer kennt je Material eine
  Textur für die Farbe) und Spiegelungen der Umgebung – ein Metall sieht ohne sie matt aus.

- Die Maus des Spiels im Editor (Play Project): Jedes `pointerlockchange` wird als ein Wechsel gemeldet, in der
  Reihenfolge (`BrowserInput`, `kern/web/kern.mjs`). Vorher wurde der Zustand beim Event gelesen; kam die Freigabe vor dem
  Event des Fangens (schnelle Rechner, die CI ab 15.12.2026), sagten beide „frei“, und Escape beendete Play nicht – `main`
  war davon rot (`input_e2e.mjs` prüft es jetzt direkt).
- Ebenso die Maus: Chromium beantwortet jede Anfrage des Fangens mit einem `pointerlockchange`. Zwei Anfragen, bevor die
  erste beantwortet ist (Play, sofort gestoppt, wieder Play), brachten zwei Events „gefangen“; das zweite galt als
  Freigabe und beendete Play (gemessen: `[true, false, true]`; in der CI „the Micro Duck shows its head camera“, der Befund
  der neuen Prüfung: „Playing …“, dann „Stopped“). `BrowserInput.lock` fragt jetzt einmal, bis die Antwort da ist; ein
  Fangen, das erst nach dem Stopp kommt, gibt die Seite gleich zurück (`releaseWhenLocked`). `input_e2e.mjs` prüft es.
- Und die Nachprüfung eine Aufgabe nach dem Event: Kam das Event der Freigabe erst danach, sagte die Nachprüfung schon
  „frei“, und das späte Event drehte den Stand noch einmal um – gemeldet `[true, false, true, false]` (CI, `main` rot am
  19.12.2026, „taken and given back at once“). Eine Änderung, die die Nachprüfung vorab meldet, ist jetzt eine gemeldete:
  ihr Event meldet nichts mehr (`early`). `input_e2e.mjs` erzwingt diese Reihenfolge („its event late“).
- `studio_e2e`, „a marquee selects everything inside“ (in der CI ab und zu rot): Die Ursache lag in der Prüfung davor.
  Beim Fliegen mit der rechten Maustaste ist die Maus gefangen, und headless Chrome meldet dann eigene Bewegungen in Paaren
  von rund 350 px hin und zurück (gemessen). Die Neigung der Kamera stößt dabei an ihre Grenze und kommt nicht zurück; in
  der CI sah sie einmal 70° nach oben, das Marquee fasste dann nur Himmel. Die Flugprüfung stellt die Blickrichtung
  jetzt wieder her.
- Projekt-Box im Outliner (24.12.2026, beim Durchgehen des Ablaufs gefunden): Bei offener Inhaltsablage in einem
  kleinen Fenster (1024×640) ist der Outliner 122 px hoch, die Projekt-Box 281 px – sie hing unter das Details-Panel,
  das ihr „Add“ verdeckte. Das Panel des Outliners scrollt jetzt (`#outlinerPanel`, `studio.css`); `studio_e2e` prüft,
  dass „Add“ im Outliner liegt und nichts es verdeckt (ohne die Änderung: verdeckt).
- Slider am Telefon (Chris, 24.12.2026: „kaum bedienbar“). Gemessen an einer Seite in Telefongröße mit echter
  Berührung: Ein Finger zog Roughness von 0,6 – der Wert blieb bei 0,59 bzw. nach dem ersten Schritt stehen. Zwei
  Ursachen: Der Slider war 16 px hoch und ließ den Browser die Bewegung als Scrollen nehmen; und er hat unter dem
  Finger keinen Fokus, die Regel „kein Neuaufbau unter dem fokussierten Eingabefeld“ griff nicht – der erste Schritt
  baute das Panel neu, der Slider war ein anderes Element, das Ziehen vorbei. Jetzt: unter einem gehaltenen Slider
  wird sein Panel nicht neu aufgebaut (`slidingIn`, `endSlide`, `kern/web/studio/studio.mjs`), und jeder Slider des
  Editors ist für Finger 44 px hoch mit 30 px Griff, quer bewegt (`touch-action: pan-y`, `studio.css`). `studio_e2e`
  prüft es mit Berührungen (CDP): der Wert folgt bis zum Ende, ein Undo-Schritt.
- Servo-Zeilen des Roboter-Panels am Telefon (Chris, 24.12.2026: „Die Zeile springt, wo man die einzelnen Motoren
  … mit Plus und Minus editieren kann, weil oben drüber die Echtzeitdaten die Zeile overflowen“). Gemessen (390 px,
  virtuelle Ente): Eine Zeile war 414 px breit in 382 px (das Panel lief 28 px seitwärts, ein Feld außerhalb), ihre
  Knöpfe 21 × 22 px; die IMU-Zeile darüber war eine Zeile Text ohne feste Breite der Zahlen und brach je nach
  Messwert um. Jetzt: Die IMU-Zeile ist immer zwei Zeilen, jede Zahl mit Vorzeichen und gleichen Stellen (34 px
  hoch, was sie auch zeigt); am Telefon (`#app.compact`) hat eine Servo-Zeile zwei Reihen – Messwerte, darunter die
  Knöpfe mit 44 × 36 px – und passt in das Panel (`renderRows` in `kern/web/studio/robot.mjs`, `.rb-imu`, `.rb-row`
  in `studio.css`). `robot_panel_e2e` prüft es in Telefongröße.
- Play am Telefon (Chris, 17.12.2026): Das Spiel eines Projekts hat dort den Bildschirm wie ein Level (EXIT), und
  FULL schaltet das Vollbild des Browsers (`#touchFull`, `kern/web/studio/studio.mjs`). Die Finger erreichen das Spiel eines Projekts: Der
  Editor gibt sie seinem `Input` (`Studio::project_touch`), das Spiel liest sie je Platz (`Input::touch_at`), kennt sein
  Bild (`Engine::view_size`, `Input::safe_area`) und gibt seine Steuerung dem Host zum Zeichnen
  (`Engine::show_touch_controls` → `StudioAppHost::touch_controls` → `status.projectPlay.touch` → `TouchOverlay`).
  SpawnCity tut das, wo seine eigene Seite die Finger nicht selbst reicht (`SpawnCity::engine_fingers`,
  `page_touch_`); `studio_play.mjs` prüft es (Sticks, ARM). `kern/web/app.mjs` zeichnet die Steuerung eines Spiels auf
  dessen eigener Seite noch nicht (`touchControlsSink`).
- Ein Tippen, kürzer als ein Bild (24.12.2026): `Input` hielt Finger nur als Zustand – ein Finger, der zwischen zwei
  Bildern aufsetzte und abhob, war weg, bevor das Spiel ihn las (`Input::touch`, `kern/src/app/app.cpp`). Er bleibt
  jetzt für dieses eine Bild (mit `began`), `end_frame` lässt ihn los – wie eine gedrückte und losgelassene Taste.
  Nativ geprüft (`input_actions_of_the_project`, `app_input_and_args`, `studio_play_project`). Das ist der Weg, auf
  dem `studio_play.mjs` ARM antippt (aufsetzen und abheben direkt nacheinander). **Die Ursache der wackligen Prüfung
  „a tap on ARM arms the drone“ ist es nicht**: Sie schlug in der CI auch mit dieser Änderung fehl (24.12.2026).
  Offen: Der Fehlschlag nennt seitdem, was das Spiel in dem Moment zeigt (Texte, Knöpfe); nach dem Setzen der Drohne
  kalibriert ihr Flugregler („stillhalten“), und ob das Tippen in diese Zeit fällt, ist nicht nachgesehen.

- Farbwähler (Chris, 24.12.2026: „Farbwahl Realtime onchange und besseren Picker“): Ein Farbfeld öffnet den Wähler des
  Editors (`openColorPicker`, `kern/web/studio/studio.mjs`) statt den des Browsers – der meldete am Telefon nur die
  bestätigte Farbe. Jede Farbe gilt sofort, eine Sitzung ist ein Undo-Schritt; `studio_e2e` prüft Ziehen, Farbton, Hex,
  feste Farbe. Offen aus derselben Nachricht: ein Satz Standard-PBR-Materialien im Content Drawer, auf Actors im
  Viewport zu ziehen.

- **Play heißt spielen, jetzt** (Chris, 23.12.2026: „Es kann nicht sein, dass man … auf Play drückt, ewig wartet. Egal,
  ob das Beispiellevel sind, neu programmierte, in Blueprint gecodete oder im Editor mit C++ geschriebene“). Auslöser:
  Die Vorlage Micro Duck hat einen Level-Blueprint ohne Klasse im Editor; Play holte erst den Compiler (106 MB) und
  übersetzte – am veröffentlichten Stand nachgestellt: 15–20 s von einem lokalen Server, ohne erreichbaren Compiler
  startete Play nie. Dass Blueprints nie im Interpreter laufen, gilt weiter; „jetzt“ wird über die Klassen erreicht:
  1. **Erledigt:** Die Blueprints der eingebauten Level (File › New; eine Liste: `game::level_templates`,
     `kern/game/demos.h`) kommen als Klassen mit dem Editor: `kern/tools/template_levels.cpp` schreibt die Vorlagen mit
     Blueprints als Projekt, `tools/build_studio.sh` baut daraus `generated/templates.classes.wasm` (8 KB), die Seite
     lädt es beim Start (`loadTemplateClasses`), bevor der Editor nach Klassen fragen darf. `studio_e2e` prüft jede
     Vorlage: Play und Simulate starten im selben Befehl. Eine neue Vorlage mit Blueprints braucht nichts weiter.
  2. **Erledigt:** Ein Blueprint ohne Klasse wird übersetzt, sobald er so dasteht – auch der eines Levels ohne Projekt
     (vorher erst bei Play). Wofür übersetzt wird, sind genau die fehlenden Blueprints, wie sie sind
     (`game::blueprints_without_class` gibt dazu eine Zahl aus ihren Namen und Schlüsseln; `Studio::classes_state`):
     Einen Actor verschieben oder eine Einstellung ändern lässt die laufende Übersetzung in Ruhe (vorher war der Stand
     die Revision der Szene – jede Änderung brach sie ab). Die Seite beginnt, wenn die Blueprints 0,4 s stehen (nicht bei
     jedem Schritt einer Eingabe; wartet Play, sofort), und holt den Compiler, sobald der Blueprint-Editor offen ist
     (`compile_worker.mjs`: `warm`). Scheiterte eine Übersetzung, ist Play der nächste Versuch (vorher: „cannot start“
     bis zur nächsten Änderung). Gemessen (Chromium headless, zwei Kerne, lokaler Server, Level-Blueprint mit zwei
     Knoten): von der Änderung bis zur geladenen Klasse 10–11 s, davon 8,4–8,8 s Übersetzung; das erste Mal mit dem
     Holen des Compilers 16 s. Play direkt nach einer Änderung wartet also noch diese 10 s.
  3. **Erledigt, erster Teil:** Die Header, mit denen jeder Klassen-Text beginnt, liest der Compiler einmal beim Bau
     (`tools/compile_pch.mjs` in `tools/build_compiler.sh`: `prelude.pch.gz`, 27 MB, 64 MB entpackt – von genau dem
     Compiler der Seite, mit dem Kit und den Argumenten der Seite, `kern/web/studio/compile_steps.mjs`). Der Bau
     beweist an den Klassen eines Levels, dass das Objekt mit und ohne Byte für Byte dasselbe ist, sonst gibt es keinen
     Header. Gemessen (wie oben): Übersetzung 1,7–2,0 s statt 8,4–8,8 s, von der Änderung bis zur geladenen Klasse
     3,6–4,1 s statt 10–11 s, das erste Mal 7,6 s statt 16 s. `studio_e2e` begrenzt die Übersetzung auf 5 s.
     Fehlt die Datei, übersetzt die Seite aus dem Text der Header wie vorher (Warnung in der Konsole).
  4. **Erledigt:** Der vorübersetzte Header kostete jede Übersetzung rund 2 s, was immer ihr Text war (unter node:
     eine Datei mit einer Zeile 2,7 s mit ihm, 0,2 s ohne). Gemessen ist es nicht das Dateisystem (eine 64-MB-Datei,
     die niemand liest, kostet nichts) und nicht die Prüfung der Eingabedateien (`-fno-validate-pch`: 2,6 s), sondern:
     Jede Übersetzung instanziierte am Ende alle Templates der Header neu. Mit `-fpch-instantiate-templates` beim Bau
     des Headers (`pchArgs`, `compile_steps.mjs`) geschieht das einmal: eine Zeile 0,45 s, die Probe 1,4 s statt 2,7 s,
     dasselbe Objekt. Im Browser (wie oben): Übersetzung 1,1 s statt 1,7–2,0 s, von der Änderung bis zur geladenen
     Klasse 2,8–2,9 s, das erste Mal 6,2 s. `studio_e2e` begrenzt die Übersetzung auf 4 s (CI-Runner mit dem ersten
     Header: 3,1 s). Welche Header wie viel kosten (je einzeln vorübersetzt, Ladezeit einer Zeile): `game/sound.h`
     1,2 s, `game/runtime.h` 1,0 s, `game/level.h` 0,6 s, `app/app.h` 0,5 s, die übrigen um 0,25 s.
  5. Offen: der Rest von der Änderung bis zur Klasse ist in dieser Messung zum großen Teil die Bildrate (Software-GL,
     1,5 Bilder je Sekunde: die Seite reicht Status und Ergebnis je Bild weiter) – auf einem Gerät mit GPU nicht
     gemessen. Von den 1,1 s sind rund 0,45 s der Header, 0,3 s das Lesen des Klassen-Texts, der Rest Code für die
     Klasse (-O3). SpawnCitys App (356 KB C++) ist mit dem Header nicht gemessen.

Die Lücke, um die es geht:

- Eine Klasse gilt für genau den Graphen, aus dem sie gebaut wurde, samt seiner Bibliotheken (`logic::blueprint_key`).
  Ein geänderter Blueprint und jeder, der ihn nutzt, braucht eine neue Klasse; in SpawnCity nutzt die App alle 34
  Bibliotheken, jede Änderung braucht also mindestens die App neu. Der Editor kompiliert sie im Browser (Schritt 5): Die
  Welt des Spiels im Viewport und Play Project laufen nie im Interpreter. Play und Simulate eines Levels
  (`LogicWorld` im Editor) warten ebenso auf die Klassen seiner Blueprints (`Studio::play`, `AfterClasses`) – auch
  „In the level“ des Lehrers (`trainerPlay`): Die Ente spielt die Bewegung, sobald die Simulation startet; hat das
  Projekt keine Blueprints, übersetzt die Seite sie erst, wenn Play oder Simulate sie braucht.
- Gemessen am 2026-12-09 (nativ, g++ -O2, ein Thread, Testkachel mit 1192 Häusern, `tests/tempo/kachel.mjs … 320`):
  als Klassen Start 14–21 ms, Drohne gesetzt nach 135–179 ms, Stadt gebaut nach 0,48 s; im Interpreter Start 2,1–2,3 s,
  gesetzt nach 112–122 s, danach 87 ms je Frame. Faktor rund 800, etwa 1,6 µs je Knoten.
- Das Profil des Interpreters ist flach (Variablen über den Hash ihres Namens, Kopien von `Value`, Pfade, Parameter als
  Text): Es ist sein Entwurf, kein einzelner Fehler (`kern/src/logic/logic.cpp`, `Runtime::run_from`, `Context`).
- Der JIT (`kern/src/logic/codegen.cpp`) übersetzt Kontrollfluss und Zahlen; alles andere ruft die Funktionen der Knoten.
  Die App von SpawnCity mit ihren Bibliotheken passt nicht hinein (`CodeLayout::kStackMost`).
- Weitere offene Punkte: SpawnCity hat zwei Quellen (`src/*.cpp` und das Projekt; der CI-Job `spawncity-wege` erzwingt,
  dass beide gleich fliegen, `kern/games/spawncity/BLUEPRINTS.md`). „Package Game“ packt das Modul des Editors ein, also
  Interpreter und JIT.
- Die Messlatte (CI-Job `spawncity-tempo`, `kern/games/spawncity/tests/tempo/`, Grenzen in `grenzen.txt`), gemessen
  am 2026-12-15 mit clang 18, -O3, ein Thread, Testkachel mit 4671 Häusern (`kachel.mjs`, Schritt 160), bis die Drohne
  gesetzt ist: Projekt als Klassen 124 ms, Quelle 108 ms (1,15-fach), Interpreter 263.871 ms (2128-fach der Klassen,
  schlechtester Frame 60 s).

### Woran gearbeitet wird

Ziel (Chris, 2026-12-15): schneller als native. Ein aus dem Projekt gebautes Spiel ist schneller als die von Hand
geschriebene Quelle; ein im Editor geänderter Blueprint fällt nie in den Interpreter, sondern läuft kompiliert, nahe an
seiner Klasse und – wo Wissen zur Laufzeit es trägt – darüber. Dabei gilt unverändert: Blueprint und C++-Text sind
dasselbe, verlustfrei in beide Richtungen, bitgenau in jeder Stufe; der C++-Text im Editor bleibt lesbar und wird nicht
schlechter lesbar. Keine Optimierung, die ein Ergebnis ändert (`-ffp-contract=off`, Kerns Mathematik, keine Fast-Math).

Ausdrücklich verworfen (Chris: inakzeptabel / Verwässerung): eine Anzeige „läuft im Interpreter“; den Interpreter nur
schneller machen; „Werte als Daten“ (der Klassen-Text wiche vom gezeigten ab und wäre langsamer).

Teilschritte – jeder ein eigener Pull Request, gemergt bei grüner CI, danach veröffentlicht und dort geprüft:

1. **Erledigt:** die falschen Warnungen im Haupt-Blueprint sind weg (#114); der Test mit der Wanduhr misst Rechenzeit
   (#113).
2. **Erledigt:** die Messlatte (#146). `tests/tempo/run.sh` misst drei Wege – Projekt als Klassen, Quelle, jeder
   Blueprint im Interpreter – und läuft in CI mit `CHECK=1`: Jedes Verhältnis bleibt unter seiner Grenze in
   `grenzen.txt` (heute 1,25 und 2500). Jeder Schritt senkt eine Grenze auf das Erreichte; erhöht wird sie nie.
3. **In Arbeit:** der Projekt-Build schneller als die Quelle (Grenze `projekt-gegen-quelle` unter 1,0). Gemessen mit
   callgrind (gleiche Kachel, gleiche Arbeit; Bauen mit -g, `tests/tempo/tempo.cpp` unter `valgrind --tool=callgrind
   --dump-instr=yes`). Jede Ursache wird mit Beleg behoben – in `blueprint.h` bzw. im erzeugten C++, der Text im Editor
   wird dabei nicht schlechter lesbar – und hier eingetragen:
   - **Behoben:** `ForLoop::next` rief für den f64-Weg (jenseits 2^53) eine Funktion außerhalb der Schleife; der Compiler
     musste annehmen, sie ändere jeden Speicher, und las jede Kette wie `self.corridors_[at].items[0].grid[it]` in jedem
     Durchlauf neu (nachgestellt mit clang -O3: 2 Multiplikationen je Durchlauf mit dem Aufruf, 0 ohne). Beide Wege stehen
     jetzt in `next()`. SpawnCity: 1,584 → 1,544 Mrd. Befehle (Quelle 1,215); `Terrain_elevation` 11,6 → 2,3 Mio.
   - Gemessen am 2026-12-16 (clang 18, -O3, Kachel Schritt 160; callgrind): Projekt 119 ms, Quelle 104 ms (1,14);
     1,558 gegen 1,230 Mrd. Befehle. Die 328 Mio. liegen fast ganz im Job einer Kachel (`run_tile` 876 gegen 671 Mio.):
     `extract` +171 Mio. (586 gegen 414), `furnish` +62 Mio. (271 gegen 209), das Lesen der Kachel +28 Mio.
     (`read_feature` 189 gegen `Decoder::step` 161). In `extract` ist es das Beschneiden: `clip_to_tile` 170 Mio., davon
     `clip_pass` 98 Mio. selbst und `add_grown<Vec2>` 37 Mio. Im Maschinencode der Schleife von `clip_pass` stehen je
     Durchlauf über die Quelle hinaus: der Schleifenwächter (`kern_pass`: Zähler lesen, vergleichen, erhöhen,
     schreiben), die Länge der Liste neu gelesen, zwei Längenprüfungen (`cmov` auf `Zero<Vec2>`), die Prüfung auf den
     f64-Weg (Länge über 2^53); dazu ist `clip_pass` in der Quelle in `extract` eingebaut, im Projekt ein Aufruf, und das
     Wachsen der Liste (`add_grown`) ein Aufruf für sich. Der Wächter und die Längenprüfung sind Verhalten des
     Blueprints (bitgenau in jeder Stufe): Sie fallen nur weg, wo der Erzeuger des C++ beweist, dass sie nichts ändern.
   - Offen, gemessen: Längenprüfung der Listenzugriffe (`List::operator[] const` 42 Mio. + `size()` 51 Mio.; Quelle 12),
     am meisten in `clip_pass` (zwei `List&`-Eingänge – der Compiler kann nicht ausschließen, dass `b` in `a` liegt),
     `read_geometry`, `extract`; die Schleifen-Grenze je Durchlauf (`kern_pass`: `count` null? 14 Mio.).
4. Der Test im Browser als Abnahme: einen Wert in einem Blueprint ändern → die Stadt steht, Play geht, im Tempo des
   Spiels. Er kommt in die CI, sobald er bestehen kann (Schritt 5).
5. Ein geänderter Blueprint wird im Browser kompiliert: genau der C++-Text, den der Bau schreibt
   (`game::blueprint_classes`), von LLVM selbst – clang und wasm-ld als WebAssembly (`@yowasp/clang`, 104 MB) in einem
   Web Worker –, als Modul von Klassen (`wasm-ld -shared`) in den laufenden Editor geladen. Bitgenau, weil es dieselbe
   Klasse ist; kein eigener Compiler daneben (verworfen: zu lang bis zur Reife, und ein zweiter Weg). Während kompiliert
   wird, läuft die alte Klasse weiter, nie der Interpreter. Teilschritte:
   - **Erledigt (#153):** der Editor ist offen gebaut (`kern/build.sh --classes-loadable`, mit `--studio` immer):
     `-fvisibility=default`, `--export-dynamic`, die gelinkten Teile der C-Bibliothek exportiert (ein erstes Linken mit
     `--trace` sagt welche). Die Beispielprojekte kommen als Modul daneben, nicht mehr eingebaut; `KernModule.loadClasses`
     verlinkt es (dylink.0, GOT.mem/GOT.func, Speicher über `kern_alloc`, Tabelle über `table.grow`). Die Klasse eines
     Engine-Objekts ist eine Zahl aus ihrem C++-Namen (`EngineObjects::Kind`), keine Adresse: Im Modul (wasm-Standard
     `hidden`) wäre `KindTag<T>` eine eigene Kopie gewesen.
   - **Erledigt (dieser Stand):** der Editor kompiliert, was ihm fehlt. `Studio::classes_missing`
     (`game::blueprints_without_class`) sagt, welche Blueprints des Programms und des Start-Levels keine Klasse haben;
     die Seite gibt dem Worker die Dokumente und die Schlüssel, deren Klassen der Editor hat (`projectClassesInput`);
     der Worker schreibt den Text selbst (`classes.wasm`: die Quellen von `tools/blueprint_cpp` für WebAssembly – Byte für
     Byte derselbe Text wie `projectClasses` –, im Editor kostete das 2–7 s auf seinem Faden) und übersetzt ihn
     (`compile_worker.mjs`, Compiler unter `generated/compiler/`: `tools/build_compiler.sh`); die Seite lädt das Modul. Die Welt im Viewport bleibt solange, Play
     wartet und startet dann. Übersetzt werden nur die Klassen, die fehlen; die übrigen stehen deklariert im Text
     (`logic::to_cpp_declared`: dieselbe Klasse ohne Rümpfe) und werden im Modul gerufen, das sie hat. Dafür hält jedes
     Modul alle Funktionen seiner Klassen (`[[gnu::used]]`-Tabelle in ihrem Kleber, `BlueprintClassesOf::loadable`) und
     exportiert alles (`wasm-ld --export-all`; was es selbst definiert, ruft es direkt, nie über einen eigenen Import),
     und der Lader findet, was frühere Module definieren. Variablen, die eins fürs Programm sind (`beside::State`), sind
     `KERN_SHARED` und nur in der Engine definiert. Gemessen (`studio_play.mjs`, Chromium headless, SwiftShader, zwei
     Kerne): ein Wert in `settings` geändert → `settings`, `settings_cpp` und die App übersetzt, 47 Klassen deklariert,
     in 100 s geladen, die Stadt steht wieder, alle 35 als Klasse; ganz übersetzt (3 MB) waren es 998 s.
   - **Erledigt (#152):** die Übersetzungszeit der Klassen (wasi-sdk clang 19, ein Kern, SpawnCitys Klassen, 3 MB C++,
     `-O0`): 82 s, davon 70 s im Frontend, und davon der größte Teil in `structs::field_count` (`nodes.h`), das von 96
     Feldern abwärts zählte. Aufwärts gezählt: 53 s (Frontend 45 s), das Objekt Byte für Byte gleich.
   - Offen, beobachtet: In der CI stand die Seite einmal 2 s still, kurz nachdem die Übersetzung begann
     (`studio_e2e`: „the editor stays as quick meanwhile“, 0 Bilder in 2 s; im zweiten Lauf 6). Lokal nie nachgestellt
     (zwei Kerne: 8–11 Bilder je Sekunde während der ganzen Übersetzung). Die Prüfung nennt jetzt die langen Aufgaben
     des Fadens der Seite (`longtask`), damit der nächste Fehlschlag die Ursache zeigt.
   - **Erledigt:** Der Compiler holt LLVM (104 MB) still. Vorher schrieb YoWASP jedes Stück in die Konsole (live über
     1000 Zeilen): Der erste Schritt von `runClang` (der Treiber, `-###`) holt ohne die Optionen des Aufrufers. Der Worker
     holt darum vorher selbst (`runClang(null, {}, {fetchProgress})`); `studio_play.mjs` prüft es (alt: 68 Zeilen, neu: 0).
   - **Erledigt:** Der Faden des Editors hielt beim Start jeder Übersetzung an (in der CI 0 Bilder in 2 s; die
     Prüfung nannte eine lange Aufgabe von 905 ms): `projectClassesInput` schreibt das Projekt als JSON (SpawnCity
     5 MB), und `json::append_number` suchte für jede Zahl die kürzeste Form mit bis zu 17 `snprintf`/`strtod`, auch für
     ganze Zahlen. Ganze Zahlen unter 2^53 schreibt es jetzt direkt, Byte für Byte derselbe Text (eine Million Zahlen und
     SpawnCitys Projekt verglichen): nativ 190–300 → 35 ms für die 5 MB.
   - **Als Nächstes:** die Übersetzung schneller (die App allein ist 356 KB C++; vorgefertigte Header) und die Grenze
     „geänderter Blueprint gegen Klassen“ messen – über Blueprint-Grenzen wird im neuen Modul nicht eingebaut.
   Grenze „geänderter Blueprint gegen Klassen“: zuerst 10, dann enger.
6. Spezialisierung, nur wo gemessen: Konstanten, direkt gebundene Aufrufe, Einbauen über Blueprint-Grenzen.
7. „Package Game“ baut kompiliert.
8. SpawnCity auf das Projekt als einzige Quelle umstellen (`src/*.cpp` entfällt).

### Regeln

- Jeder Teilschritt ist ein eigener Pull Request mit einem Thema. Gemergt wird bei grüner CI (Merge-Commit, kein
  Force-Push). Veröffentlicht wird nur von `main` bei grüner CI. Danach die veröffentlichten Seiten prüfen, auch die
  Konsole des Browsers.
- Diese Datei im selben Pull Request fortschreiben.
- Vor jedem Pull Request vollständig prüfen, so weit es ohne CI geht (native Tests, betroffene Browser-Tests).
- Kein Test wird abgeschwächt oder übersprungen. Folgt ein Test einer geänderten Anzeige, prüft er weiter dieselbe Sache.
- Ursachen beheben, keine Umwege. Kein Caching: Jeder Lauf übersetzt alles (`kern/tools/run_dir.sh`).
- Im Viewport stehen keine Hinweistexte und keine Knöpfe.
- Box3D (`kern/third_party/box3d`) wird nur über den dokumentierten Patch geändert.
- SpawnCity (`kern/games/spawncity/`): Die Firmware (`firmware/`), der unverändert übernommene Code des Originals
  (`web/audio/`; `PARITY.md` nennt die Teile) und `web/view/original.html` bleiben, wie sie sind. TON, MUSIK und RESET
  bleiben. Die Ente bleibt neutral. Keine Runden, keine XP, kein Teilen, keine Freunde-Lobby, keine Missionen.
- Jedes veröffentlichte Update des Spiels bekommt einen Eintrag oben in
  `kern/games/spawncity/web/view/changelog_menu.mjs` (Berliner Zeit, nur neue Punkte), als kleiner Pull Request.
  Änderungen nur am Editor brauchen keinen.
- Der Server „mag“ (`kern/docs/lehrer-mag.md`): nur über `kern/tools/mag-*.sh`, keine Systeminstallationen, nur eigene
  Branches, kein Push auf `main` von dort, nicht für SpawnCity.
- Sprache: Dokumentation deutsch; Code, Kommentare und Commits englisch; mit Chris deutsch. Keine Aufwandsschätzungen in
  Entwicklertagen.

### Bauen und prüfen

- Native Tests der Engine (ASan, UBSan): `kern/tests/run.sh` – ein Teil des Namens wählt aus:
  `kern/tests/run.sh studio_logic`.
- Die Engine als WebAssembly: `kern/build.sh` (wasi-sdk 25, `WASI_SDK`); der Editor als eine Seite: `tools/build_studio.sh`.
- Ein Spiel nativ aus seinem Projekt: `kern/tools/build_native.sh --project <x.kproject> [--classes] -o <out> <quellen>`.
- Tests im Browser (Playwright): `kern/tests/e2e/blueprint_e2e.mjs` (Blueprint-Editor),
  `kern/games/spawncity/tests/studio_play.mjs` (SpawnCity im Editor), `kern/games/spawncity/tests/run_tests.sh`.
- `studio_e2e`, „the editor stays as quick meanwhile“: geprüft wird, was am Editor liegt – er zeichnet jedes Bild, das
  der Browser ihm in den 10 s der Übersetzung anbietet (`requestAnimationFrame`), und sein Faden ist höchstens die
  Hälfte der Zeit belegt: was er rechnet (CPU-Uhr des Fadens) und was seine Skripte ihn halten, Warten eingeschlossen
  (`long-animation-frame`). Vorher zählten erst die Bilder gegen die davor (sechs rote Läufe, 23./24.12.2026: Auf dem
  Software-GL der CI teilen sich Übersetzer und Zeichnen die Kerne, der Browser bot 2 bis 8 Bilder an), dann die
  langen Aufgaben des Browsers. In denen steckt sein eigenes Warten, ohne Skript der Seite und ohne Rechnen: gemessen am 25.12.2026
  (zwei Kerne) 10,3 s lange Aufgaben in 10 s bei 63 von 63 gezeichneten Bildern, davon 0,29 s gerechnet; in der CI am
  selben Tag 15,2 s in einer Aufgabe (`main` rot). Was die eine in der CI war, ist nicht gemessen (12 Übersetzungen
  hier: keine über 0,26 s; dort sind die Kartenserver erreichbar, hier nicht) – hält ein Skript des Editors, schlägt
  die Prüfung weiter fehl und nennt es. Auf einem Gerät mit GPU ist das Tempo während der Übersetzung nicht gemessen.
- Tempo: `kern/games/spawncity/tests/tempo/run.sh` (`CHECK=1`: mit den Grenzen; der Interpreter braucht Minuten).
- CI (`.github/workflows/`): „CI“ (`ci.yml`: Tests, Build, Browser-Tests, `deploy` nach `gh-pages`), „SpawnCity“
  (`spawncity.yml`), „Pollen-Referenz“. Ein Lauf dauert 40–60 Minuten; der Bau-Job darf 75 Minuten.

### Wo was steht

- Blueprints: `kern/include/kern/logic/logic.h` (Graph, `Value`, `Instance`, `Runtime`, `NativeBlueprint`),
  `kern/src/logic/logic.cpp` (Interpreter, Schlüssel, `Runtime::add`), `codegen.cpp` (JIT), `notation.cpp` (C++-Text
  schreiben und lesen, der Kleber der Klassen: `native_glue`), `kern/include/kern/logic/blueprint.h` (womit der C++-Text
  kompiliert).
- Editor: `kern/src/studio/` (`logic_edit.cpp`: Blueprint-Editor – auf welchem Blatt ein Knoten steht, sagt allein
  `Studio::sheet_of`: für die Ansicht, für Find, Reveal und Breakpoints (vorher drei Stellen: Reveal öffnete
  für einen frisch gesetzten, noch unverdrahteten Knoten das falsche Blatt); `project_play.cpp`: das Spiel im Editor),
  `kern/web/studio/` (`studio.mjs`, `logic.mjs`, `game.mjs` mit den deutschen Texten), `kern/docs/studio.md`.
- Programm und Projekt: `kern/src/game/program.cpp`, `project.cpp`, `kern/docs/project.md`, `kern/docs/app.md`.
- SpawnCity (`kern/games/spawncity/`): `src/` (von Hand), `tools/cpp_to_blueprint.py` im Wurzelordner (macht daraus das
  Projekt), `level/spawncity.kproject`, `BLUEPRINTS.md`, `tests/`.
  Der Konverter schreibt einen Namen der 64-Bit-Zahlen (`using VoiceId = u64;`, `EngineObjects::Kind`) nur dort als
  u64, wo der Typ laut Compiler auch einer ist – nie nach dem letzten Namen allein: ein `Kind` eines Enums des Spiels
  (`TouchPlay::Finger::Kind`) ist nicht das `Kind` der Engine.
