# Referenzvergleich: Kern (IST) gegen Pollens Simulator (SOLL)

Die Micro Duck ist ein Roboter von Pollen Robotics. Ihre Policies wurden in Pollens Simulator
trainiert: MuJoCo mit dem Motormodell BAM. **Dieser Simulator ist das SOLL.** Kern simuliert
denselben Roboter mit Box3D, unverändert eingebunden. **Das ist das IST.**

Zwei verschiedene Solver rechnen nie dieselben Zahlen. Verlangt ist deshalb nicht Gleichheit auf das
Bit, sondern: Jede Abweichung ist **gemessen**, hat eine **Grenze**, und wo sie die Grenze noch nicht
einhält, steht das offen im Bericht. Niemand vermutet mehr, woran es liegt. Der Vergleich sagt es.

MuJoCo ist dabei **Prüfstand, nicht zweiter Physikkern**: Es läuft nur im Workflow
`Pollen-Referenz`, nie im Produkt. Kern hat genau eine Physik.

## Was läuft

| Seite | Wer rechnet | Aufruf |
|---|---|---|
| SOLL | Pollens eigener Code, unverändert: das MJCF, der BAM-Aufbau und die Policy-Schleife aus `scripts/infer_policy.py` von `microduck_rl`. Nur Fenster und Tastatur fehlen; eine Stelle ist berichtigt (BAMs Reibungsindex, siehe unten). | `tools/referenz/pollen_soll.py` |
| IST | Kern: dieselbe Ente wie im Studio und im Lehrer, Box3D. | `kern_lehrer --referenz ist.json --policies kern/third_party/microduck` |
| Vergleich | Grenzen aus `tools/referenz/toleranzen.json` | `tools/referenz/vergleich.py ist.json soll.json --policy velstand.onnx` |

Die Stände der Referenz sind in `tools/referenz/quelle.json` festgenagelt (microduck_rl, BAM,
MuJoCo). Der Workflow holt genau diese, baut Kern, rechnet beide Seiten **in jedem Lauf neu** und
legt `ist.json`, `soll.json` und `bericht.md` als Artefakt ab. Nichts wird zwischen Läufen behalten.

Alle Werte stehen in SI-Einheiten des echten Roboters. Kern rechnet die Ente in Box3D in anderen
Einheiten (siehe unten) und rechnet an genau einer Stelle zurück.

## Was verglichen wird

**1. Das Modell in Ruhe.** Home-Pose, Weltachsen. Hier gibt es keinen Solver und deshalb keine
Ausrede: Die Werte müssen bis auf die Rundung von 32-Bit-Zahlen gleich sein.

- Masse, Schwerpunkt und Trägheitstensor jedes Glieds, so wie **Box3D sie hält** (nicht wie der
  Import sie schrieb);
- Lage der Glieder, Gelenkpunkte, Gelenkachsen, Gelenkgrenzen, Home-Winkel;
- Gesamtmasse, Gesamtschwerpunkt und die Trägheit des ganzen Roboters um seinen Schwerpunkt.

**2. Die Policy allein.** 64 feste Beobachtungen gehen durch Kerns eingebautes Netz, durch Kerns
ONNX-Leser und durch onnxruntime. Die Aktionen müssen gleich sein.

**3. Ein Servo am Prüfstand.** Ein Gelenk, ein Arm mit Gewicht, waagrechte Achse. Pollens Aktuator
(derselbe Aufbau wie am Roboter) und Kerns Servogesetz (`lehrer::simulate_servo`) bekommen dieselben
Sollwerte: große und kleine Stufen, ein Chirp, Halten gegen die Schwerkraft, ein fast leerer Arm.
Verglichen wird der Winkel über die Zeit. **Erst wenn ein einzelnes Gelenk das SOLL trifft, lohnt
sich Arbeit am ganzen Roboter.**

**4. Der Roboter auf seiner Policy.** Stehen, Laufen mit zwei Kommandos, Drehen: dieselben
Kommandos auf beiden Seiten, `velstand.onnx`, Aktionen im Maßstab 1 wie im Training. Kontakt­
simulationen laufen nach wenigen Schritten auseinander, ein Vergleich Schritt für Schritt wäre
sinnlos. Verglichen wird, was der Roboter **tut**: Bleibt er stehen, wie schnell läuft und dreht er,
wie hoch steht der Rumpf, wie stark arbeiten Gelenke und Aktionen (Effektivwerte).

**5. Die Sohlen auf dem Boden.** Gemessen, noch ohne Grenzen: erst messen, dann ändern.

- die Hülle der Sohle auf beiden Seiten (größter Abstand der Hüllen, die Standfläche) und Pollens
  Kontaktparameter (Reibung, `condim`, `solref`, `solimp`, Löser-Optionen), so wie MuJoCo sie nach
  dem Laden hält;
- in jedem Lauf je Fuß: Anteil der Zeit am Boden, Zahl der tragenden Kontaktpunkte, Normalkraft,
  Druckpunkt und benutzte Fläche auf der Sohle, Eindringtiefe. Die Punkte stehen im Rahmen des
  Fußes in der Home-Pose, auf beiden Seiten gleich. Die Reibkraft gibt nur das SOLL aus; Box3D
  hält sie je Kontaktfläche, Kerns Schnittstelle gibt je Punkt nur die Normalkraft.
- je Fuß der Hebel gegen Verdrehen: Last der Punkte mal ihr Abstand vom Druckpunkt, je Newton. Mit
  Reibung an den Punkten ist das, mal Reibwert und Last, das Moment, das den Fuß am Drehen um die
  Hochachse hindert. Ein Punkt allein: 0.
- eine Sohle am Prüfstand: die linke Sohle allein unter 0,37 kg (das halbe Gewicht), eine Sekunde
  in Ruhe, dann ein Moment um die Hochachse, das um 0,02 N·m je Sekunde wächst. Wie sie liegt und
  bei welchem Moment sie sich dreht, ohne dass der Gang entscheidet, wie der Fuß steht.

**6. Auf Rollschuhen.** Gemessen, noch ohne Grenzen: die Rollen-Ente mit `roller.onnx` bei Kommando
0,4 m/s, im SOLL so, wie `infer_policy.py --roller` sie laufen lässt (Szene `scene_rollers.xml`,
Lagerreibung 0,003 N·m je Rad, Start 13,5 mm höher, Aktionsmaßstab 0,8 aus Pollens Manifest). Der Weg
nach 4 und 8 s entscheidet, was Kerns Test `micro_duck_rolls_forward_on_its_skates` verlangen darf.

## Grenzen und Urteil

Jede Prüfung hat in `toleranzen.json` eine **Freigabegrenze** (`grenze`). Wo Kern sie heute nicht
einhält, steht daneben der **Stand heute** (`stand`): so weit ist Kern weg, weiter darf es nicht
werden.

| Urteil | Bedeutung | Workflow |
|---|---|---|
| ok | innerhalb der Freigabegrenze | grün |
| offen | über der Freigabegrenze, innerhalb des Stands: bekannte, bezifferte Abweichung | grün, Bericht sagt „Freigabe: NEIN" |
| FEHLER | über dem Stand, oder über der Grenze ohne Stand | rot |

Ein `stand` wird nur **enger** gestellt, nie weiter: Wer eine Abweichung verkleinert, zieht ihn
nach. Ist er an der Freigabegrenze angekommen, wird er gelöscht. Eine Freigabegrenze ändert man
nicht, um grün zu werden.

## Einheiten: die Ente ist in Box3D viermal so groß

Erin Catto schreibt in Box3Ds Handbuch: Box3D ist auf MKS-Einheiten abgestimmt, bewegte Körper
sollen **größer als 1 cm** sein, abgestimmt ist es auf bewegte Formen **zwischen 0,1 und 10 Metern**
([Box3D Overview](https://box2d.org/documentation3d)). Die Glieder der Ente sind 2 bis 4 cm groß:
über der harten Untergrenze, unter dem abgestimmten Bereich. Die Toleranzen des Solvers (Linear
Slop 5 mm, Speculative Distance 20 mm) sind feste Längen und wären ein Viertel eines Glieds.

Kern wählt deshalb für die Ente andere **Einheiten**: Länge ×4, Zeit ×2, Masse ×64. Die
Schwerkraft bleibt damit 9,81. Das ist ein Wechsel des Einheitensystems und keine andere Physik:
Der Test `physics_scale_is_a_unit_system` zeigt, dass ein frei hängendes Servo-Bein in 1-facher
und 4-facher Größe **Bit für Bit gleich** läuft. Umgerechnet wird an einer Stelle
(`game::kWalkerScale`, `scaled()` in `walker.cpp`). Box3Ds eigene Stellschraube
`b3SetLengthUnitsPerMeter` gilt für die ganze Welt und kommt nicht in Frage, weil in einem Level
Autos und Roboter zusammen vorkommen.

Für den ganzen Roboter beweist das der CI-Job „skala": Der Referenzlauf dieses Dokuments (IST), gebaut
in Skala 1, 4 und 16, ist **Bit für Bit gleich** – jedes Gelenk, der Rumpf, der Motorprüfstand, die
Sohlen, in jedem Tick (`tools/referenz/skala.py`, `docs/physics.md` „Die Skala ändert nichts").
Umgerechnet werden dafür auch die Größen des Lösers: Kontaktweichheit, Steifigkeit der
Gelenkbindung und Box3Ds feste Längen.

Was dabei **nicht** mitskaliert, sind Box3Ds feste Längen und Frequenzen. Genau das ist der Zweck:
In Einheiten des echten Roboters ist der Slop dann 1,25 mm statt 5 mm. Ob das Ergebnis stimmt,
entscheidet nicht diese Überlegung, sondern Teil 3 des Vergleichs, der in echten Einheiten misst.

## Offene Abweichungen

Der Bericht des letzten Laufs ist die Wahrheit (Artefakt `pollen-referenz`, `bericht.md`). Diese
Liste erklärt, was dahinter steht.

### Erledigt

**Rotorträgheit.** Pollens Motormodell rechnet die Trägheit des Servo-Rotors durch das Getriebe
mit: 0,0018 kg·m² je Gelenk (MuJoCo: `armature`), das Hundertfache der Trägheit eines Glieds. Als
Scheibe auf dem Glied machte sie den ganzen Roboter um x, y und z 4,2-, 5,3- und 14-mal zu träge.
Heute ist sie ein Zustand des Drehgelenks (`JointComponent::armature`, Box3D-Patch
`kern/third_party/box3d/kern-armature.patch`): Die Trägheit des ganzen Roboters ist 1,000 / 1,000 /
1,000 des SOLL.

**Motor.** Kern rechnet Pollens BAM-Gesetz (`game::ServoMotor`, Modell `xl330-m6`,
`servo_motor_step`). Am Prüfstand liegt der Winkel eines Gelenks im Mittel 0,005 rad neben dem SOLL
(vorher 0,05), Grenze 0,02. Kleine Stufen von 0,05 rad: SOLL 0,027 rad Ausschlag, Kern 0,028.

**„Gelenkzittern im Stand“ war ein Messfehler.** Gemessen waren 0,105 rad/s gegen 0,006 im SOLL.
Die Bewegung saß in den vier Kopfgelenken und begann nach 4 s: Der Daemon des Roboters lässt die
Ente sich umsehen, wenn sie 2 s still steht (`GameWorld::idle_walker`). Pollens Simulator hat das
nicht. Die Referenzläufe halten den Kopf jetzt gerade (`walker_look` in `kern_lehrer --referenz`).
Damit: Gelenkgeschwindigkeit 0,0057 gegen 0,0060 rad/s, Gelenkwinkel um Home 0,0428 gegen 0,0447.
Beides innerhalb der Freigabegrenze.

**So rechnet Pollens Simulator - und Kern jetzt auch (3.12.2026).** Die drei großen Abweichungen
(der Rumpf stand zu still, kleine Kommandos liefen nicht an, Laufen und Drehen zu langsam; früher
B1 bis B3) hatten eine gemeinsame Ursache: Kern hat andere Gleichungen gelöst als MuJoCo. Gemessen
wurde das mit drei Werkzeugen: Pollens Aktionen in Kern nachgespielt (offener Kreis, Bahn gegen
Bahn), die Streuung beider Simulatoren (neun Läufe mit 0,1 mm anderer Starthöhe: das SOLL streut
1 bis 2 %) und BAMs Reibungsbudget Tick für Tick. Was MuJoCo rechnet, steht in seinem Quelltext
(3.10.0, `engine_collision_convex.c`, `engine_core_constraint.c`); Kern rechnet es für den Roboter
jetzt genauso (`docs/physics.md` Abschnitt 5a, Box3D-Patch `KERN: contact points`, `soft contact`,
`tree`):

1. **Kontaktpunkte der Sohle.** MuJoCo stellt ein Netz nicht mit einer Fläche auf eine Ebene. Seine
   Regel (`mjc_PlaneConvex`): der tiefste Eckpunkt der konvexen Hülle, gefunden durch Bergsteigen
   entlang der Hüllenkanten ab Ecke 0, dazu höchstens zwei seiner Nachbarn, die unter der Ebene
   liegen und mindestens 0,3 × Hüllradius (10,65 mm) vom ersten Kontakt entfernt sind. Der Bericht
   prüft die Regel an jedem Kontaktpunkt des SOLL (Abschnitt 5). Beim Laufen steht der Fuß damit
   in 65 bis 87 % seiner Bodenzeit auf einem einzigen Punkt und dreht frei darauf.
2. **Kontaktgesetz.** Je Punkt eine Reibungspyramide aus vier Kanten e = n ± μ t; jede Kante ist
   eine Kraft f ≥ 0 mit R f = aref − a, aref = −b v + k d(r) r. k und b kommen aus `solref`
   (0,02 s, 1), die Impedanz d(r) aus `solimp` (0,9 bis 0,95 über 1 mm), R = 2 μ² (1 + μ²) (1 − d) /
   (d m) mit der Punktmasse m = 1 / `body_invweight0` (Knöchel: 5,943 1/kg). Die Kraft wirkt auf
   die *gelenkige* Trägheit des ganzen Roboters, nicht auf die 30 g des Fußes.
3. **Gelenkreibung.** BAMs Reibungsbudget ist in MuJoCo eine weiche Zeile auf der Gelenkgeschwindigkeit
   (`frictionloss`, von Pollen steif gestellt: `BAM_STIFF_SOLREF_FRICTION`), in derselben Lösung wie
   die Kontakte.
4. **Ein Schritt.** MuJoCo löst Gelenke, Kontakte und Reibung einmal je 5-ms-Schritt aus dem Zustand
   am Schrittanfang und ändert dann das Tempo einmal (halbimplizites Euler). Kern hat dieselben
   Kräfte vorher in 64 Teilschritten gelöst: glatter und physikalisch genauer, aber nicht das, worauf
   die Policies trainiert sind. Erst mit dem einen Schritt stimmen das Wiegen im Stand und der
   Sohlen-Prüfstand.
5. **Die Last am Gelenk.** BAMs Reibung wächst mit der Last, die ein Getriebe trägt. Kern liest sie
   als Impulsbilanz des Teilbaums hinter dem Gelenk (`World::joint_inertial_torque`). Dort lag ein
   eigener Fehler: Die Suche nach dem Teilbaum hielt die Gelenke, die nur eine Kollision abschalten
   (zwischen Rumpfschale und Beinen), für Verbindungen und nahm dann nur das eine Glied hinter dem
   Gelenk. Gefunden am Servoprotokoll (Abschnitt 7 des Berichts), behoben.
6. **Alles, was den Boden berührt.** Sohlen, Gehäuse, Schalen, Schnabel und die Reifen der
   Rollschuhe berühren nach demselben Gesetz, jedes Glied mit seiner eigenen Punktmasse
   (`body_invweight0`). Die Reifen stehen wie die Sohlen auf den Punkten, die MuJoCo findet (je Rad
   einer), und ihre Lager haben die Reibung des Skripts (0,003 N·m, als `frictionloss`-Zeile mit der
   Weichheit der Radgelenke).
7. **Der Vergleich selbst.** Pollens Skript startet den Roboter 8 mm über dem Stand (Rumpf auf
   0,125 m), gibt das Kommando als Sprung und der Policy die Gelenkgeschwindigkeit des laufenden
   Ticks. Kerns Referenzlauf tut jetzt dasselbe (`GameWorld::set_walker_script_timing`, Start in
   `kern_lehrer --referenz`); das Spiel und der Roboter behalten die Glättung des Kommandos und die
   einen Tick alte Gelenkgeschwindigkeit des Trainings.

Die Zahlen, mit denen MuJoCo dabei rechnet und die nur es selbst kennt (Hüllen mit Kantengraph,
`body_invweight0`, `dof_invweight0`, `solref`, `solimp`), stehen in
`kern/third_party/microduck/mujoco_constants.json`. `tools/referenz/simulatorwerte.py` schreibt die
Datei aus dem SOLL, der Importer liest sie, und der Workflow prüft sie in jedem Lauf gegen den
Simulator. Der Bericht prüft außerdem, was Kern daraus macht (Abschnitt 1: Kontaktgesetz je Form,
Gelenkreibung als Zeile).

### Wo das SOLL nicht Pollens Skript ist, wie es ist

An einer Stelle, und sie ist im SOLL-Skript vermerkt (`pollen_soll.py`, `run`). BAMs Regler für die
CPU (`bam/mujoco.py`, Stand 62bd8ce) zieht die eigene Reibung eines Gelenks aus dessen Last ab,
indem er `efc_id` mit der Gelenknummer vergleicht. `efc_id` einer Reibungszeile ist aber die Nummer
des Freiheitsgrads, und hinter dem freien Gelenk des Rumpfs liegen beide um fünf auseinander: Die
Beine behalten ihre eigene Reibung in der Last, den übrigen Servos wird die eines anderen Gelenks
abgezogen. BAMs Aktuator für das Training (`bam/mjlab.py`, `_dof_friction_force`) nimmt die Nummer
des Freiheitsgrads, und am Prüfstand des Modells (ein Gelenk, Nummer 0) ist beides gleich. Die
Policies sind also mit dem richtigen Index trainiert, und das SOLL rechnet mit ihm. Was dieselben
Läufe mit dem Regler geben, wie er ausgeliefert ist, steht daneben (Bericht, Abschnitt 7): Laufen
0,070 statt 0,072 m/s, Drehen 1,29 statt 1,35 rad/s, auf Rollschuhen 0,142 statt 0,162 m/s.

Gegen dieses SOLL lokal gemessen (IST / SOLL, Stand `versuch/mujoco-schritt`):

| Prüfung | vorher (gegen das SOLL von damals) | jetzt | Grenze |
|---|---|---|---|
| 0,2 m/s: Laufgeschwindigkeit | 0,000 / 0,070 | 0,0695 / 0,0721 | 10 % |
| 0,4 m/s: Laufgeschwindigkeit | 0,139 / 0,170 | 0,1646 / 0,1695 | 10 % |
| Drehen: Drehrate | 0,77 / 1,29 | 1,332 / 1,350 | 10 % |
| Stehen: Gelenkgeschwindigkeit | 0,0045 / 0,0060 | 0,0055 / 0,0060 | 20 % |
| Stehen: Rumpfdrehung | 0,0018 / 0,041 | 0,0387 / 0,0413 | 25 % |
| Rumpfhöhe Stehen / 0,2 / 0,4 / Drehen | bis 7 mm zu tief | auf 0,5 mm | 3 mm |
| Rollschuhe: Weg in 8 s | 0,11 / 1,05 m | 1,157 / 1,181 m | 10 % |
| Aufheben (`alpha_ground_pick`): tiefster Punkt der Schnabelspitze | | 27,6 mm nach 2,36 s / 27,7 mm nach 2,32 s; 81,2 / 80,4 mm vor dem Start | (gemessen) |
| home bis zum Umkippen (1,06 s), Tick für Tick | | Gelenke auf 0,17 mrad (Effektivwert), Rumpf auf 0,21 mm | (gemessen) |
| home danach: Rumpfhöhe, Drift, Gelenkwinkel | 4 Zeilen über der Schranke | 1,4 mm, 0,0 mm, 5,6 % | 3 mm, 20 mm, 15 % |
| Sohlen-Prüfstand: Einsinken | 0,31 / 0,167 mm | 0,167 / 0,167 mm | |
| Sohlen-Prüfstand: Drehmoment bei 0,01 / 0,1 / 1 rad | | 0,0072 / 0,0231 / 0,0396 gegen 0,0073 / 0,0232 / 0,0397 N·m | |

Die Ente läuft dabei in den Maßstäben 1, 4 und 16 Bit für Bit gleich. Dafür nehmen Körper, die so
integriert werden, nicht mehr an Box3Ds kontinuierlicher Kollision teil: Sie griff bei 2 mm
Sohlenweg je Schritt ein, was es in MuJoCo nicht gibt.

### Offen

**Der umgefallene Roboter (Lauf „home“ nach 2 s).** Eine Zeile bleibt offen: die
Drehgeschwindigkeit des liegenden Rumpfs (IST 0,014, SOLL 0,028 rad/s; Grenze 25 %, Stand 75 %).
Hier vergleicht der Bericht zwei verschiedene Modelle: Im Training kollidieren nur die Sohlen (mit
Reibung) und die Servogehäuse (ohne, `CollisionCfg FULL_COLLISION`), und so baut Kern den Roboter,
dazu Schalen für Rumpf und Kopf. Pollens Testszene lässt dagegen die Netze des MJCF kollidieren
(Rumpf, Hüfte, Bein, Schnabel, alle mit Reibung). Solange der Roboter auf den Sohlen steht, ist das
dasselbe; liegt er, liegt er auf anderen Formen.

**Stehen.** Die Gelenkgeschwindigkeit des stehenden Roboters ist Haften und Gleiten der Knöchel und
Knie: wenige kurze Rucke je Sekunde. Der Effektivwert über 6 s streut im SOLL selbst zwischen
0,0047 und 0,0066 (neun Läufe mit 0,1 mm anderer Starthöhe). Kern liegt mit 0,0055 darin; die
Grenze von 20 % gegen einen einzelnen Lauf ist enger als diese Streuung.

**Integration.** MuJoCos Euler-Schritt lässt einen fallenden Körper je Sekunde Fallzeit um g · dt / 2
= 24,5 mm/s voreilen. Kern tut das für den Roboter jetzt auch. Für alles andere in der Welt (Bälle,
Kisten) bleibt Box3Ds genauere Integration in Teilschritten.

**Spiel.** Das Trainingsmodell hat an jedem Servo ein Spielgelenk von ±1°. Kern hat keines.
Pollens CPU-Simulator läuft in der Voreinstellung ebenfalls ohne (`scene.xml`), deshalb ist das
hier kein Unterschied zwischen IST und SOLL, sondern einer zwischen beiden und dem Training.

**Was das für Kerns eigene Inhalte heißt.** Der Lauf „aufheben“ zeigt: In Pollens Simulator kommt
die Schnabelspitze bis 27,7 mm über den Boden, in Kern jetzt auch (27,6 mm). Mit der alten Physik
stand der Rumpf einige Millimeter zu tief und der Schnabel reichte tiefer. Kerns Socke ist ein
Haufen von 27,5 mm Höhe: Der Schnabel streift ihn jetzt nur noch, in keinem Feld des Bissfensters
(`kern_lehrer --biss-fenster`) kommt die Socke mit hoch. Dasselbe gilt für die Netze, die Kern selbst
auf der alten Physik trainiert hat (Sprung, Spielen). Diese Inhalte müssen auf der richtigen Physik
neu vermessen und neu trainiert werden; bis dahin sind ihre Tests rot.

**Noch nicht verglichen:** die übrigen acht Netze (Aufstehen, Hinsetzen, Schießen, Rolle, Ducken auf
Rollen ...). Wo sie den Boden mit mehr als den Sohlen berühren, sind die Formen im Training und in
Pollens Testszene verschieden.
