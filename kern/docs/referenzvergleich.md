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

**3. Der Roboter auf seiner Policy.** Stehen, Laufen mit zwei Kommandos, Drehen: dieselben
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

