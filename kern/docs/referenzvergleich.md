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
| SOLL | Pollens eigener Code, unverändert: das MJCF, der BAM-Aufbau und die Policy-Schleife aus `scripts/infer_policy.py` von `microduck_rl`. Nur Fenster und Tastatur fehlen. | `tools/referenz/pollen_soll.py` |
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

### Offen

**B1 – Der Rumpf steht in Kern zu still.** Im Stand dreht sich der Rumpf im SOLL mit 0,041 rad/s
(Effektivwert), während die Gelenke fast ruhen (0,006 rad/s): Der Roboter wiegt sich auf seinen
Sohlen. In Kern sind es 0,0018 rad/s. Der alte Wert 0,0085 enthielt die Kopfbewegung des Leerlaufs
und hat die Abweichung kleiner gezeigt, als sie ist; der Stand in `toleranzen.json` ist deshalb neu
gemessen (0,956 relativ) und nicht aus dem alten fortgeschrieben. Auch die Aktionen sind im Stand
kleiner (0,0415 gegen 0,0634).

**B2 – Kleine Kommandos, Laufgeschwindigkeit, Drehrate.** Bei Kommando 0,2 m/s läuft der Roboter im
SOLL mit 0,070 m/s, in Kern bleibt er stehen: Die Policy stellt eine geneigte Pose ein und hält sie.
Bei 0,4 m/s läuft Kern 0,133 gegen 0,170 m/s, beim Drehen 0,78 gegen 1,29 rad/s. Die Rumpfhöhe
liegt beim Laufen und Drehen 3 bis 7 mm unter dem SOLL. Schon im Stand sinkt die Ente in den ersten
0,2 s um 1,7 mm ein, im SOLL bleibt sie auf Starthöhe; Box3Ds Linear Slop (5 mm, im Maßstab 4 also
1,25 mm des echten Roboters) erklärt davon den größeren Teil.

Was daran dreht, ist gemessen (nur IST, lokal, mit Schaltern, die nicht im Code geblieben sind;
SOLL-Werte aus dem Bericht). Keines davon ist übernommen, weil jedes eine andere Prüfung
verschlechtert:

| Änderung (nur im Versuch) | 0,2 m/s: Tempo | 0,4 m/s: Tempo | Drehen | Preis |
|---|---|---|---|---|
| heute | 0,000 | 0,133 | 0,780 | |
| SOLL | 0,070 | 0,170 | 1,292 | |
| Bodenkontakt weicher: `contact_hertz` 9 statt 30 | 0,068 | 0,147 | 0,855 | Rumpf im Stand 4,5 mm zu tief (heute 1,5) |
| Rotor nach dem Kontakt-Löser noch einmal an das Gelenk binden, vor und nach dem Lagen-Schritt | 0,074 | 0,146 | 0,772 | die umgefallene Ente („home“) kommt nicht zur Ruhe: Rumpf 1,55 rad/s gegen 0,026 |
| dasselbe nur am Ende des Sub-Steps | 0,046 | 0,126 | 0,826 | Rumpf beim Laufen 2,2 rad/s gegen 0,95 |
| Gelenkgeschwindigkeit als Winkeldifferenz über einen Schritt (wie ein Encoder) | 0,000 | 0,141 | 0,660 | |
| Policy sieht die Gelenkgeschwindigkeit dieses Ticks statt des vorigen | 0,000 | 0,151 | 0,703 | |

Zwei Dinge wirken damit nachweislich, beide im Kontakt. Die Wirkung ist gemessen, die Erklärung
dahinter ist aus dem Code gelesen und noch nicht einzeln belegt:

1. **Der Boden gibt in MuJoCo nach, in Kern kaum.** MuJoCos Kontakt ist weich (`solref` 0,02 s):
   Daher das Wiegen im Stand (B1), und daher kippt die geneigte Pose bei 0,2 m/s in den ersten
   Schritt. Mit weicherem Kontakt läuft Kern bei 0,2 m/s wie das SOLL. Die Ente sinkt
   dabei aber 3 mm tiefer ein, weit mehr als eine Feder dieser Frequenz unter ihrem Gewicht
   nachgäbe. Vermutlich, weil Box3D die Weichheit auf die Masse der berührenden Form bezieht, hier
   der wenige Gramm schweren Sohle, und nicht auf den Roboter darüber. Eine Zahl einzustellen
   reicht deshalb nicht.
2. **Rotor und Kontakt konvergieren langsam gegeneinander.** Der Kontakt-Löser sieht nur das
   leichte Glied, nicht den Rotor dahinter, der das Hundertfache wiegt. Je Sub-Step bekommt das
   Glied den Kontaktimpuls ganz, der Rotor holt ihn im nächsten zu 99 % zurück. Die Lage wird mit
   der Geschwindigkeit des Glieds fortgeschrieben, als gäbe es den Rotor nicht: Unter Last geben
   die Gelenke nach. Das ist der Grund für 64 Sub-Steps und vermutlich für das Überfahren der
   Gelenkgrenze (B3) und einen Teil des Tempos. Beheben kann das nur ein Löser, der Gelenk und Rotor zusammen
   rechnet (direkter Gelenk-Löser); eine andere Reihenfolge im Patch tut es nicht (Tabelle).

Dazu ein Unterschied im Aufbau des Vergleichs, kein Physikfehler: Pollens Skript gibt der Policy
die Gelenkgeschwindigkeit des laufenden Ticks, Kern die des vorigen (wie im Training, mit 20 ms
Verzögerung). Wirkung siehe letzte Zeile der Tabelle.

**Ursache von B1 und B2, gemessen (2.12.2026): die Kontaktpunkte der Sohle.** MuJoCo stellt ein
Netz nicht mit einer Fläche auf eine Ebene. Seine Regel (`mjc_PlaneConvex`): der tiefste Eckpunkt
der konvexen Hülle des Netzes, gefunden durch Bergsteigen entlang der Hüllenkanten ab Ecke 0, und
dazu höchstens zwei seiner Nachbarn entlang dieser Kanten, die unter der Ebene liegen und
mindestens 0,3 × Hüllradius (10,65 mm) vom ersten Kontakt entfernt sind. Die Sohlenhülle hat 4964
und 5029 Ecken, ihre Unterseite ist auf 0,1 mm eben. Der Bericht prüft die Regel an jedem
Kontaktpunkt des SOLL (Abschnitt 5, „Regel für die Kontaktpunkte"): Alle 3700 Punkte sind Ecken der
Hülle, alle 1755 weiteren Punkte Nachbarn der ersten Ecke, nie mehr als drei je Fuß. Die Folgen:

- Beim Laufen und Drehen steht der Fuß im SOLL in 65 bis 87 % seiner Bodenzeit auf einem einzigen
  Punkt und dreht frei darauf (condim 3: ein Punkt hält kein Drehmoment um die Hochachse). Kern
  stellt die Sohle auf bis zu vier verteilte Punkte von Box3Ds Hülle, die das Verdrehen bremsen
  („Anteil der Bodenzeit auf einem einzigen Punkt" im Bericht).
- Im Stand wechselt die Punktmenge im SOLL laufend: meist drei Punkte, dazwischen einzelne Ticks
  mit einem. Jeder Wechsel stößt den Roboter an, das ist die Rumpfbewegung von 0,041 rad/s. Es ist
  ein Verhalten des Simulators, nicht des Roboters; die Policies sind darauf trainiert.

Lokal gegen dieselben SOLL-Daten gemessen, mit dieser Regel in Kern (Versuchs-Branch
`versuch/fusskontakt`, nicht in diesem Stand): Drehen 1,31 gegen 1,29 rad/s, Laufen bei 0,4 m/s
0,178 gegen 0,170 m/s, bei 0,2 m/s 0,057 gegen 0,070, Rumpfbewegung im Stand 0,043 gegen 0,041
rad/s. Noch nicht übernommen, weil der Stand dabei in Gelenkwinkel und Gelenkgeschwindigkeit
schlechter wird als heute. Der Grund dafür ist ebenfalls gemessen: Am Hüft-Roll-Gelenk laufen Rotor
und Glied auseinander, weil das Bein nur über den 6 g schweren Hüftbügel am Rotor hängt und der
Löser je Durchgang nur dessen Drehimpuls weiterreicht (Rotor gegen Glied: Differenz 0,82 bei
Geschwindigkeit 1,07; alle anderen Gelenke unter 0,09).

**B3 – Gelenkgrenze.** Wird die Ente geworfen oder rollt sie (`roulade`), überfährt ein Gelenk
seinen Anschlag um bis zu 0,033 rad (Rolle: 0,048), erlaubt sind in den Tests 0,02. Der Anschlag
selbst ist steif gerechnet (240 Hz, Dämpfung 2). Vermutlich kommt das Überfahren aus Punkt 2: Der
Kontakt schiebt das leichte Glied je Sub-Step über den Anschlag, bevor der Rotor es hält. Mit den
Scheiben auf den Gliedern (vor dem Rotor am Gelenk) blieb es unter 0,02.

**B4 – Spiel.** Das Trainingsmodell hat an jedem Servo ein Spielgelenk von ±1°. Kern hat keines.
Pollens CPU-Simulator läuft in der Voreinstellung ebenfalls ohne (`scene.xml`), deshalb ist das
hier kein Unterschied zwischen IST und SOLL, sondern einer zwischen beiden und dem Training.

**Noch nicht verglichen:** Drehmomente und Kontaktkräfte, die Rollen-Ente und die übrigen neun
Netze.
