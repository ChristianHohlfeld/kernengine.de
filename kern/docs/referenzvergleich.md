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

**Gelenkgrenze.** Wurde die Ente geworfen oder rollte sie (`roulade`), überfuhr ein Hüftgelenk
seinen Anschlag um 0,033 rad (Rolle: 0,048), erlaubt sind in den Tests 0,02. Der Anschlag selbst
war steif gerechnet (240 Hz). Ursache war die Reihenfolge im Löser: Gelenke vor Kontakten, und der
Kontakt sieht nur das leichte Glied, nicht den Rotor dahinter. Das Glied wurde mit dem
fortgeschrieben, was der Kontakt ihm in diesem Sub-Step gegeben hatte. Jetzt wird die Rotor-Zeile
nach den Kontakten noch einmal gerechnet, bevor die Lagen fortgeschrieben werden
(`b3SolveArmatures` im Patch): 0,0065 rad (Rolle 0,010).

**Die Ente ohne Policy („home“).** Auf den Servos allein steht sie nicht, im SOLL wie in Kern. Wann
ein aufrechter Roboter kippt, entscheidet das letzte Bit: Kern fiel bisher nach etwa 1,7 s, seit dem
Rotor-Schritt nach 2,7 s. Ein festes Fenster misst dann auf einer Seite den Fall und auf der
anderen das Liegen. Verglichen wird deshalb, wie sie liegt: jede Seite ab 1 s nach dem eigenen
Fall; die Fallzeiten stehen im Bericht. Der Lauf dauert dafür 8 s statt 4.

### Offen

**B1 – Der Rumpf steht in Kern zu still.** Im Stand dreht sich der Rumpf im SOLL mit 0,041 rad/s
(Effektivwert), während die Gelenke fast ruhen (0,006 rad/s): Der Roboter wiegt sich auf seinen
Sohlen. In Kern sind es 0,0018 rad/s. Der alte Wert 0,0085 enthielt die Kopfbewegung des Leerlaufs
und hat die Abweichung kleiner gezeigt, als sie ist; der Stand in `toleranzen.json` ist deshalb neu
gemessen (0,956 relativ) und nicht aus dem alten fortgeschrieben. Auch die Aktionen sind im Stand
kleiner (0,0415 gegen 0,0634).

Mit dem Rotor-Schritt nach den Kontakten steht Kern noch stiller: Gelenkgeschwindigkeit 0,0018
(SOLL 0,0060), Gelenkwinkel um Home 0,034 (SOLL 0,045), Rumpf 0,0006. Die 0,0057 von vorher trafen
das SOLL zufällig: Es war das Rauschen der nicht auskonvergierten Glieder, nicht das Wiegen des
SOLL. Mit vierfacher Sub-Step-Rate sinkt es ebenso (0,0038). Beide Prüfungen sind damit offen und
haben einen Stand bekommen; das ist dieselbe Abweichung wie beim Rumpf, jetzt ehrlich gemessen.

**B2 – Kleine Kommandos, Laufgeschwindigkeit, Drehrate.** Bei Kommando 0,2 m/s läuft der Roboter im
SOLL mit 0,070 m/s, in Kern bleibt er stehen: Die Policy stellt eine geneigte Pose ein und hält sie.
Bei 0,4 m/s läuft Kern 0,133 gegen 0,170 m/s, beim Drehen 0,78 gegen 1,29 rad/s. Die Rumpfhöhe
liegt beim Laufen und Drehen 3 bis 7 mm unter dem SOLL. Schon im Stand sinkt die Ente in den ersten
0,2 s um 1,7 mm ein, im SOLL bleibt sie auf Starthöhe; Box3Ds Linear Slop (5 mm, im Maßstab 4 also
1,25 mm des echten Roboters) erklärt davon den größeren Teil.

Was daran dreht, ist gemessen (nur IST, lokal, mit Schaltern, die nicht im Code geblieben sind;
SOLL-Werte aus dem Bericht). Die Versuche unter „heute“ sind nicht übernommen, weil jeder eine
andere Prüfung verschlechtert. Die Zeilen ohne anderen Vermerk sind vor dem Rotor-Schritt gemessen:

| Änderung (nur im Versuch) | 0,2 m/s: Tempo | 0,4 m/s: Tempo | Drehen | Preis |
|---|---|---|---|---|
| vor dem Rotor-Schritt nach den Kontakten | 0,000 | 0,133 | 0,780 | |
| heute (mit diesem Schritt) | 0,000 | 0,142 | 0,748 | Drift beim Drehen 3,7 cm (SOLL 1,3) |
| SOLL | 0,070 | 0,170 | 1,292 | |
| Bodenkontakt weicher: `contact_hertz` 9 statt 30 | 0,068 | 0,147 | 0,855 | Rumpf im Stand 4,5 mm zu tief (heute 1,5) |
| Rotor-Zeile zusätzlich am Ende jedes Sub-Steps | 0,074 | 0,146 | 0,772 | ein Hüftgelenk meldet im Stand dauernd 0,15 rad/s, ohne sich zu bewegen |
| Rotor-Zeile nur am Ende des Sub-Steps | 0,046 | 0,126 | 0,826 | Rumpf beim Laufen 2,2 rad/s gegen 0,95 |
| vierfache Sub-Step-Rate (fast auskonvergiert) | 0,000 | 0,147 | 0,741 | |
| heutiger Stand und `contact_hertz` 9 | 0,075 | 0,149 | 0,769 | Rumpf 5 bis 7 mm zu tief |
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
2. **Der Kontakt rechnet mit der Masse der Sohle, nicht des Roboters.** Box3Ds Kontaktzeile kennt
   nur die Form, die berührt: ein Glied von wenigen Gramm. Dass dahinter Rotoren stehen, die das
   Hundertfache wiegen, und der ganze Roboter, erfährt sie erst über die Gelenkzeilen, Sub-Step für
   Sub-Step. Daran hängen die 64 Sub-Steps. Und daran hängt, dass die Weichheit des Kontakts
   (`contact_hertz`) sich auf die Sohle bezieht: 9 Hz gibt unter dem ganzen Roboter 3 mm nach statt
   0,2 mm. MuJoCo rechnet in Gelenkkoordinaten, dort ist die wirksame Masse am Kontakt die des
   Roboters. Auskonvergieren allein schließt die Lücke nicht (Tabelle, vierfache Rate): Es fehlt
   die Weichheit, und die lässt sich erst richtig einstellen, wenn der Kontakt die wirksame Masse
   kennt. Das ist die Aufgabe des direkten Gelenk-Lösers.

Dazu ein Unterschied im Aufbau des Vergleichs, kein Physikfehler: Pollens Skript gibt der Policy
die Gelenkgeschwindigkeit des laufenden Ticks, Kern die des vorigen (wie im Training, mit 20 ms
Verzögerung). Wirkung siehe letzte Zeile der Tabelle.

**B3 – Spiel.** Das Trainingsmodell hat an jedem Servo ein Spielgelenk von ±1°. Kern hat keines.
Pollens CPU-Simulator läuft in der Voreinstellung ebenfalls ohne (`scene.xml`), deshalb ist das
hier kein Unterschied zwischen IST und SOLL, sondern einer zwischen beiden und dem Training.

**Noch nicht verglichen:** Drehmomente und Kontaktkräfte, die Rollen-Ente und die übrigen neun
Netze.
