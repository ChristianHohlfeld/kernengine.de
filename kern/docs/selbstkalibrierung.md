# Selbstkalibrierung: Die Ente findet ihre Nullpunkte und die Einbaulage ihrer IMU selbst

Stand: 25.12.2026. Das Verfahren steht als Studie im Lehrer und besteht in der Simulation. **Auf einer echten Ente ist
es nicht gelaufen**, und im Daemon und im Panel ist es noch nicht eingebaut.

## Worum es geht

Einer Ente, die nicht kalibriert ist, fehlen zwei Dinge: der Nullpunkt jedes Gelenks (der Servo meldet den Winkel plus
einen Fehler) und die Einbaulage der IMU. Von Hand ist beides mühsam (Chris, 24.12.2026: „sowas von unmenschlich“).
Die Servos allein verraten den Fehler nicht, sie melden gegen ihren eigenen Nullpunkt. Es braucht etwas, dessen
wahre Lage bekannt ist. Das Modell, auf dem das Laufnetz trainiert ist, kennt zwei solche Dinge: die Anschläge der
Gelenke und die Richtung der Schwerkraft in einer bekannten Haltung.

## Das Verfahren (`kern/include/kern/lehrer/nullpunkte.h`)

1. **Gelenke** (`simulate_stop_run`, `fit_stops`): Die Ente liegt auf dem Rücken. Ein Gelenk nach dem anderen drückt
   sacht gegen beide Enden seines Wegs. Die simulierte Ente hat dieselben Enden (den Anschlag, oder den eigenen Körper
   im Weg); der Unterschied ist der Nullpunktfehler, für jedes Gelenk einzeln. Die zwei Enden prüfen einander: Bei
   einer Ente, die gebaut ist wie das Modell, weichen beide gleich ab. Tun sie es nicht (`mismatch`), sind es nicht die
   Enden des Modells, und dieser Nullpunkt gilt nicht.
2. **IMU** (`simulate_attitudes`, `fit_mount`): Mit eingestellten Gelenken ruht die Ente auf dem Rücken, auf dem Bauch
   und steht. Die Drehung, die die Schwerkraft des Modells auf die gemessene dreht, ist die Einbaulage. Liegen allein
   reicht nicht: Dort zeigt die Schwerkraft beide Male entlang einer Linie, die Drehung um sie bleibt unsichtbar
   (gemessen ohne das Stehen: 2,4 bis 12,6° Fehler).

## Gemessen

`kern_lehrer --nullpunkte-studie --anschlaege --fehler GRAD --seed N [--echt-profil hd1910-b]`: Eine simulierte Ente
bekommt zufällige Fehler, wird irgendwie hingelegt, ihre Sensoren rauschen. Exit 0 nur, wenn nichts über 2° bleibt.

| Ente | Gelenke, schlechtestes | IMU |
|---|---|---|
| sechs Enten (Seeds 3–8), Fehler bis 10°, Servos wie im Modell | 0,01–0,09° | 0,08–0,97° |
| Seed 9, Fehler bis 20°, andere Servos (`hd1910-b`) | 0,83° | 0,85° |
| Seed 3, Fehler bis 10°, andere Servos, nur Gelenke | 1,81° | – |

Bei der letzten lagen Nacken und Kopf-Nicken daneben (1,2° und 1,8°), und genau diese zwei meldeten Enden, die sich um
2,3° und 3,6° widersprechen; alle anderen blieben unter 0,1°. Die Selbstprüfung hat dort angeschlagen.

**Was die Zahlen nicht sagen:** Die Anschläge der simulierten Ente sind genau die des Modells. Ob die gedruckten
Teile einer echten Ente dort anschlagen, ist nicht gemessen; davon hängt die Genauigkeit ab. `mismatch` zeigt einen
falschen Bereich, aber keinen Anschlag, der an beiden Enden gleich weit verschoben ist.

## Was nicht reichte

Zuvor: eine Folge von Haltungen am Boden, und eine Suche nach den 17 Fehlern, mit denen die Simulation dasselbe misst
(`fit_zero_error`; ohne `--anschlaege`). CMA-ES ließ im Mittel 5,3° (schlechtestes 10,5°), kleinste Quadrate mit
besserer Folge 3,5° (7,0°). Es lag nicht an der Rechenzeit: Der gefundene Stand passte besser zur Aufzeichnung
(0,0007) als die wahren Fehler (0,0017). Die Haltungen legen Knie, Hüfte und Nacken nicht fest.

## Als Nächstes

1. In den Daemon: ein Vorgang, der die Bewegungen mit kleiner Kraft fährt, misst und die Kalibrierung vorschlägt. Die
   erwarteten Enden sind eine kleine Tabelle aus dem Modell; mag wird dafür nicht gebraucht. Vorher zu klären: wie
   wenig Kraft genügt, und welche Kabel der Weg bis zum Anschlag spannt (Kopf drehen).
2. Ein Knopf im Panel, mit dem Ergebnis je Gelenk und der Selbstprüfung; ohne sie wird nichts geschrieben.
3. An der echten Ente messen, ob ihre Anschläge die des Modells sind.
4. Lockere Schraube, neu angesetztes Bein: derselbe Vorgang für ein einzelnes Bein.
