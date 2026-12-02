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

**A1 – Rotorträgheit als Scheibe auf dem Glied.** Pollens Motormodell rechnet die Trägheit des
Servo-Rotors durch das Getriebe mit: 0,0018 kg·m² je Gelenk (MuJoCo: `armature`). Das ist das
Hundertfache der Trägheit eines Glieds. MuJoCo legt sie auf das **Gelenk**: Sie wirkt nur, wenn
sich das Gelenk bewegt. Box3D hat dafür keine Schnittstelle und kein Getriebe-Gelenk. Kern legt sie
deshalb als dünne Scheibe auf das **Glied** (`add_armature` in `walker.cpp`). Am einzelnen Gelenk
stimmt die Trägheit dann. Der ganze Roboter aber wird träger, auch wenn sich kein Gelenk bewegt:
gemessen das **4,2-, 5,3- und 14-Fache** um x, y und z. Er kippt und dreht sich also langsamer als
in Pollens Simulator. Das Spielglied `mouth` trägt zusätzlich eine fünfzehnte Scheibe, die der
Roboter nicht hat. Der Import selbst ist exakt: Ohne die Scheiben stimmen alle Tensoren.

**A2 – Motor.** SOLL ist BAM: ein spannungsgeführter Gleichstrommotor mit Reibungsmodell M6. Kern
rechnet einen Positionsregler mit Steifigkeit, Dämpfung, Reibung und Momentgrenze
(`xl330_profile`). Gemessen:

- Bei Kommando 0,2 m/s läuft der Roboter im SOLL mit 0,06 m/s. In Kern **bleibt er stehen**: Die
  Policy gibt Aktionen, die Gelenke rühren sich nicht.
- Im Stand ist es umgekehrt: In Kern zittern die Gelenke mit 0,11 rad/s, im SOLL mit 0,005.
- Bei 0,4 m/s läuft Kern 16 % langsamer (0,107 gegen 0,127 m/s), beim Drehen 31 % langsamer
  (0,72 gegen 1,04 rad/s).

**A3 – Spiel.** Das Trainingsmodell hat an jedem Servo ein Spielgelenk von ±1°. Kern hat keines.
Pollens CPU-Simulator läuft in der Voreinstellung ebenfalls ohne (`scene.xml`), deshalb ist das
hier kein Unterschied zwischen IST und SOLL, sondern einer zwischen beiden und dem Training.

Am Prüfstand (ein Gelenk) liegt Kerns Winkel im Mittel 0,05 rad neben dem SOLL, bei Stufen von
0,5 rad. Bei kleinen Stufen (0,05 rad) bewegt sich Pollens Servo nur 0,027 rad weit, Kerns 0,041.

**Noch nicht verglichen:** Drehmomente und Kontaktkräfte, die Rollen-Ente und die übrigen neun
Netze.
