# Selbstkalibrierung: Die Ente findet ihre Nullpunkte und die Einbaulage ihrer IMU selbst

Stand: 25.12.2026. Eingebaut in Lehrer (Simulation), Daemon und Panel, geprüft an der simulierten und der virtuellen
Ente. **Auf einer echten Ente ist es nie gelaufen und seit dem 25.12.2026 gesperrt.**

## Gesperrt

Chris fragte, ob sich der Kopf über sein Kabel hinausdrehen kann. Er kann: `StopProbe` dreht ein Gelenk, bis es stehen
bleibt, bis zu 1¾ Umdrehungen weit, und der Daemon gibt dem Servo dafür unterwegs eine andere Mitte. Die Drehung des
Kopfs hat an den gedruckten Teilen keinen Anschlag. Der Daemon lehnt Kalibrieren an einer echten Ente darum ab
(`self_calib_ready`), das Panel zeigt den Knopf nicht, auch nicht an einer Ente, deren Daemon es noch täte.

Am 25.12.2026 lief es an Chris' Ente, bevor die Sperre fertig war: Alle 14 Gelenke wurden abgelehnt, die Kalibrierdatei
blieb, wie sie war, und der Kopf hatte sein Kabel aufgewickelt.

Gemessen an Pollens Teilen (Dreiecksnetze des Modells ohne Akku, die anderen Gelenke auf null, auf ein Viertel Grad;
`tools/referenz/anschlaege.py`):

| Gelenk (links) | Grenze im Modell | die Teile berühren sich bei |
|---|---|---|
| Kopf drehen | ±170° | **nirgends** |
| Hüfte vor/zurück | ±90° | **nirgends** |
| Hüfte drehen | −25° bis 30° | −23,75° (Akkuhalter); oben nirgends |
| Hüfte seitlich | ±22° | −23,5°; 25,75° |
| Knie | ±90° | −110,25°; 70,75° (Fuß an Hüfte, hängt am Fußgelenk) |
| Fußgelenk | ±90° | −79,25°; 73,5° |
| Hals | −90° bis 60° | unten nirgends; 66,75° |
| Kopf nicken | ±90° | −65,75°; 96° |
| Kopf neigen | ±25° | −7,5°; 13,75° (Servogehäuse des Modells, nicht die einer HD-1910) |

Die Enden in `kStopTable` sind also zum Teil die Grenzen des Modells, die in der Simulation wie Anschläge wirken, an der
Ente aber nicht da sind. Was unten in der Simulation gemessen ist, sagt darum nichts über eine echte Ente. Gebaute Enten
haben außerdem andere Servos und einen anderen Akku als diese Teile.

**Die Schwerkraft ersetzt die Anschläge nicht.** Auf dem Rücken zieht sie an Beinen, Hals und Kopf, und ein Servo zeigt
ein Moment als Regelfehler. Gerechnet mit den Massen des Modells und 1,03 N·m/rad Steifigkeit:

| Gelenk | größtes Moment | ein Schritt des Gebers | Schwerpunkt 3 mm anders | Kabel mit 5 mN·m |
|---|---|---|---|---|
| Hals | 0,218 N·m | 0,4° | 2,2° | 1,3° |
| Kopf nicken | 0,092 N·m | 1,0° | 4,4° | 3,1° |
| Hüfte vor/zurück | 0,046 N·m | 2,0° | 3,6° | 6,2° |
| Hüfte drehen | 0,045 N·m | 2,0° | 4,8° | 6,4° |
| Kopf drehen | 0,027 N·m | 3,4° | 14,6° | 10,7° |
| Knie | 0,023 N·m | 3,9° | 3,7° | 12,4° |
| Fußgelenk | 0,004 N·m | 20° | 11,3° | – |

Die Ente fällt bei 8° Fehler an Knie oder Knöchel, 4° hält sie aus. Die 3 mm und 5 mN·m sind angenommen, nicht gemessen.

## Der optische Weg

Vorgabe von Chris (25.12.2026, nach einer Prüfung durch ChatGPT): Die Suche nach Anschlägen ist als Verfahren beendet. Es
fehlte eine unabhängige Beobachtung der echten Ente. Die liefert das Telefon: Die Ente liegt kraftlos auf dem Rücken,
niemand hält sie, und ein Löser findet aus Bildern und Servo-Rohwerten alle Nullpunkte zugleich. Bis das an einer echten
Ente gemessen ist, bleibt die Sperre. Fest gilt: Servos kraftlos, bis die Nullpunkte bekannt sind; kein Servo bekommt eine
andere Mitte; was nicht zu sehen, zu unsicher oder widersprüchlich ist, lässt die Kalibrierung scheitern.

**Machbarkeit, nur in der Simulation** (`tools/referenz/optik_nullpunkte.py`; 12-mm-Marker, vier schräge Bilder rundum,
0,3 Bildpunkte Rauschen, Brennweite und Verzerrung unbekannt, Nullpunkte bis 12° falsch, vier Enten je Zeile, jede Zeile
mit den Fehlern der vorigen):

| Was nicht stimmt | Mittel | 95 % | schlechtestes Gelenk |
|---|---|---|---|
| nur die Kamera | 0,06° | 0,13° | 0,31° |
| dazu Getriebespiel 1,5° | 0,35° | 0,72° | 0,75° |
| dazu Druckfehler 0,1 mm / 0,1° je Teil | 0,41° | 0,85° | 0,94° |
| dazu Marker in gedruckten Sitzen, 0,1 mm / 0,2° | 0,42° | 0,80° | 1,01° |
| statt dessen Marker von Hand geklebt, 0,5 mm / 1° | 0,72° | 1,60° | 2,46° |

Alle 14 Gelenke sind zu sehen, auch die Drehung des Kopfs. Ein einzelnes Bild von oben reicht nicht: Es sieht nicht alle
Teile. Das meiste vom Rest ist das Spiel der Getriebe. Die Bilder sind gerechnete Marker-Ecken, keine Fotos.

**Was das Laufnetz verträgt** (`velstand_hd1910`, 782 g, `--eval --task velocity`, ein Nullpunktfehler in Messwert und
Ziel, Studie ohne Code im Repository). Ohne Fehler läuft es 0,217 m/s und fällt in 4 von 32 gestörten Episoden:

| Fehler | vorwärts (verlangt 0,3 m/s) | Stürze von 32 |
|---|---|---|
| alle Gelenke zufällig bis 1° | 0,21–0,23 m/s | 3 |
| bis 2° | 0,14–0,20 m/s | 3–4 |
| bis 3° | −0,05–0,10 m/s | 2–3 |
| bis 4° | 0,11–0,15 m/s | 2–4 |
| bis 6° | 0,09–0,15 m/s | 5–9 |
| ein Gelenk allein, 5°: Hüfte vor/zurück | 0,04 / 0,10 m/s | 2–3 |
| Knie | 0,17 / 0,10 m/s | 1–2 |
| Fußgelenk | −0,01 / 0,23 m/s | 2–4 |
| Hals | 0,16 / 0,23 m/s | 3 |
| Beine drehen, Hüfte seitlich, Kopf nicken, drehen, neigen | 0,20–0,22 m/s | 2–4 |

Bis 1° je Gelenk merkt man nichts, ab 2° läuft sie langsamer, ab 3° kommt sie mitunter nicht mehr voran. Es zählen Hüfte
vor/zurück, Knie und Fußgelenk. Das ist die Grenze, an der ein Verfahren gemessen wird; von Hand geklebte Marker liegen
mit 1,6° (95 %) darüber.

**Ohne Marker geht es auch, noch nicht jedes Mal.** Versuch vom 25.12.2026 (noch nicht im Repository): vier gerenderte
Bilder einer Ente mit Druckfehlern, Getriebespiel, Kabeln, anderen Farben und anderem Licht; der Löser zeichnet das Modell
und sucht dessen Kanten in den Bildern. Wo er ankommt (Seeds 1, 2, 3, 5, 7; Start 6° bis 12° falsch), bleiben rund 0,5° im
Mittel und höchstens 1,3°, so gut wie mit Markern in Sitzen. Bei Seed 0 und 8 (Start bis 12° falsch) verrennt sich ein
Bein. Das ist zu sehen: Bei einer richtig gefundenen Ente liegen 73 bis 78 % der Kanten, wo das Bild sie hat, bei einem
verrannten Bein 7 bis 51 %.

**Offen, in dieser Reihenfolge:** (1) der Start: jede Ente finden oder ablehnen; dann echte Fotos; (2) Schnabel und Einbaulage der IMU (eine unabhängige
geometrische Referenz; die Schwerkraft allein sieht das Gieren nicht); (3) die Kamera in Kern Studio und der Löser als
Funktion der Engine, an der nur Geometrie, Marker, Gelenke und Grenzen vom Roboter kommen; (4) Messung an einer echten
Ente gegen eine zweite, unabhängige Messung.

---

*Ab hier: das gesperrte Verfahren, wie es war.*

## Für den Menschen

Roboter-Panel, **Kalibrieren**: Ente auf den Rücken legen, Knopf drücken. Sie bewegt etwa fünf Minuten lang ein Gelenk
nach dem anderen. Dann steht im Panel groß, dass man sie auf die Füße stellen soll (der Bildschirm des Telefons bleibt so lange an); sie merkt selbst, dass sie steht, und ist fertig.
*Stopp* oder *Alle loslassen* beendet es jederzeit; danach lässt sich die Kalibrierung davor zurückholen. Nach einer
nachgezogenen Schraube oder einem neu angesetzten Bein: noch einmal.

## Wie es geht (`kern/include/kern/robot/self_calib.h`)

Die Servos melden gegen ihren eigenen Nullpunkt, sie verraten den Fehler nicht. Zwei Dinge sind ohne sie bekannt: wo
der Weg eines Gelenks endet (sein Anschlag, oder der eigene Körper im Weg) und wo unten ist.

1. **Gelenke** (`StopProbe`): Auf dem Rücken drückt ein Gelenk nach dem anderen gegen beide Enden. Der Unterschied zu
   den Enden des Modells (`kStopTable`) ist der Nullpunktfehler. Die zwei Enden prüfen einander: Widersprechen sie
   sich um mehr als 2°, gilt der Wert nicht. Zwei Durchgänge, der zweite aus der Ruhelage des Modells.
2. **Kraft**: Der Servo drückt so stark, wie sein Ziel dem Gelenk vorauseilt; dieser Vorsprung ist begrenzt, was
   auch immer im Weg steht. Jedes Gelenk beginnt mit 0,35 rad (rund 38 % der Haltekraft); nur eines, dessen Enden sich
   widersprechen, bekommt bis 0,65 rad (rund 71 %). Gemessen: mit 0,10 bis 0,15 bleiben Gelenke in der Reibung hängen,
   der Nacken hebt den Kopf erst ab etwa 0,40 sicher.
3. **IMU** (`mount_from_gravity`): Schwerkraft auf dem Rücken und im Stand geben die Einbaulage, wie falsch sie auch
   war. Der Winkel zwischen beiden hängt nicht von ihr ab; weicht er über 3° vom Modell ab, wird nichts geschrieben.
   **Völlig verdreht montiert** (bis eine halbe Umdrehung): Ein Servo zählt nur eine Umdrehung und nimmt kein Ziel
   außerhalb. Liegt ein Ende dort, bekommt er unterwegs eine andere Mitte (Offset-Register, `recentre` im Daemon). Die
   alten Mitten liegen vorher in `self-calibration-offsets.json` und kommen zurück, wenn der Vorgang ohne Ergebnis
   endet – nach einem Stromausfall beim nächsten Start.
4. **Geschrieben** wird nur, wenn alles stimmt, und nur in die Kalibrierdatei (`zero_raw`, `calibrated`,
   `imu_mount_quat`, die beiden Freigaben). In die Servos nur die Mitte der Gelenke, die sonst über ihre Umdrehung hinauskämen. Beides kommt mit *Zurückholen* zurück.

Dieselbe `StopProbe` bewegt die simulierte Ente (`kern/src/lehrer/nullpunkte.cpp`), daher stammt die Tabelle:
`kern_lehrer --nullpunkte-tabelle > kern/src/robot/self_calib_table.inc`, neu zu schreiben, wenn sich das Modell ändert
(`lehrer_self_calibration_finds_its_errors` merkt es).

## Gemessen in der Simulation

`kern_lehrer --nullpunkte-studie --fehler GRAD --seed N [--echt-profil hd1910-b]`: zufällige Fehler, irgendwie
hingelegt, Sensoren mit Rauschen.

| Ente | Gelenke, schlechtestes | IMU |
|---|---|---|
| Seeds 3, 8; bis 10°, die zweite mit anderen Servos (`hd1910-b`) | 0,11° | 0,14° |
| Seed 9; bis 30°, `hd1910-b` | 0,34° | 0,22° |
| Seeds 15, 13; bis 60° und 170° | 0,03° | 0,14° |
| Seeds 21, 22, 23; bis 179° – völlig verdreht, eine mit `hd1910-b` | 0,06° | 0,19° |

Alle 14 Gelenke der Beine, des Halses und des Kopfs, auch das Drehen des Kopfs.

An der virtuellen Ente (`calibrates_itself`), deren Servos wie echte nur eine Umdrehung zählen: Gelenke bis 179°, IMU
170° verdreht, danach liest jedes Gelenk auf 0,07° richtig; mittendrin gestoppt, liest jedes wie vorher.

## Was es nicht tut

- **Der Schnabel** wird mit eingemessen, hält aber nichts auf: Kein Netz benutzt ihn. Seine Enden sind die Anschläge
  des Modells, in der Simulation ist er nicht mitgefahren.
- **Kabel**: Der Kopf dreht einmal bis an beide Anschläge (170° je Seite, der Weg des Modells), mit derselben
  Kraftleiter wie alle Gelenke. Hält ihn vorher etwas auf, widersprechen sich die Enden, und nichts wird geschrieben.
- **Ein schiefer Boden** geht in die Einbaulage ein. Von einer ruhigen Hand unterscheidet es den Stand daran, dass die
  Schwerkraft drei Sekunden lang auf ein halbes Grad stillsteht.
- **Eine falsche Richtung** (`direction`) sieht es nicht: Beide Enden tauschen dann nur.
- **Ob die gedruckten Anschläge die des Modells sind**, ist nicht gemessen. Sind beide Enden eines Gelenks gleich weit
  verschoben, fällt es nicht auf.

## Was nicht reichte

Eine Folge von Haltungen am Boden und die Suche nach den Fehlern, mit denen die Simulation dasselbe misst (der Weg
des Lernens): 5,3° im Mittel mit CMA-ES, 3,5° mit kleinsten Quadraten. Es lag nicht an der Rechenzeit – der gefundene
Stand passte besser zur Aufzeichnung als die wahren Fehler; verschiedene Fehler sehen am Boden gleich aus.
